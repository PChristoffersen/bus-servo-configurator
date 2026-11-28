<script lang="ts">
  import type { ConnectionState, RegisterValue, ServoTelemetry } from "../lib/device-types";

  type ServoConfiguration = {
    id: number;
    baudRateCode: number;
    minAngleLimit: number;
    maxAngleLimit: number;
    pCoefficient: number;
    iCoefficient: number;
    dCoefficient: number;
    maxTorque: number;
    positionOffset: number;
    mode: number;
  };
  type ServoConfigurationDraft = Record<keyof ServoConfiguration, string>;
  type ServoConfigurationResponse = {
    ok: boolean;
    error?: string;
    servo_id: number;
    baud_rate_code: number;
    changed_field_count: number;
    identity_changed: boolean;
    registers?: RegisterValue[];
  };

  export let servoId: number;
  export let servo: ServoTelemetry | undefined;
  export let servoDetected: boolean;
  export let detectedServoCount: number;
  export let connection: ConnectionState;
  export let eepromRegisters: RegisterValue[] | null;
  export let eepromLoading: boolean;
  export let eepromError: string | null;
  export let onRefreshEeprom: (servoId: number) => void;
  export let onServoIdChange: (servoId: number) => void;

  const SERVO_BAUD_RATES = [
    { code: 0, rate: 1000000 },
    { code: 1, rate: 500000 },
    { code: 2, rate: 250000 },
    { code: 3, rate: 128000 },
    { code: 4, rate: 115200 },
    { code: 5, rate: 76800 },
    { code: 6, rate: 57600 },
    { code: 7, rate: 38400 }
  ];
  const MAX_POSITION_OFFSET = 4095;
  const POSITION_OFFSET_SIGN_BIT = 0x0800;
  const POSITION_OFFSET_MAGNITUDE_MASK = 0x07ff;
  const MAX_SIGNED_POSITION_OFFSET = POSITION_OFFSET_MAGNITUDE_MASK;
  const POSITION_CENTER = 2048;
  const SERVO_MODES = [
    { value: 0, label: "Position" },
    { value: 1, label: "Constant speed" },
    { value: 2, label: "PWM" },
    { value: 3, label: "Step" }
  ];

  function emptyDraft(): ServoConfigurationDraft {
    return {
      id: "",
      baudRateCode: "",
      minAngleLimit: "",
      maxAngleLimit: "",
      pCoefficient: "",
      iCoefficient: "",
      dCoefficient: "",
      maxTorque: "",
      positionOffset: "",
      mode: ""
    };
  }

  function readConfiguration(registers: RegisterValue[]): ServoConfiguration | null {
    const values = new Map(registers.map((register) => [register.address, register.value]));
    const readByte = (address: number) => values.get(address);
    const readWord = (address: number) => {
      const low = readByte(address);
      const high = readByte(address + 1);
      return low === undefined || high === undefined ? undefined : low | (high << 8);
    };

    const id = readByte(5);
    const baudRateCode = readByte(6);
    const minAngleLimit = readWord(9);
    const maxAngleLimit = readWord(11);
    const maxTorque = readWord(16);
    const pCoefficient = readByte(21);
    const dCoefficient = readByte(22);
    const iCoefficient = readByte(23);
    const positionOffset = readWord(31);
    const mode = readByte(33);
    if (
      id === undefined || baudRateCode === undefined ||
      minAngleLimit === undefined || maxAngleLimit === undefined ||
      maxTorque === undefined || pCoefficient === undefined ||
      iCoefficient === undefined || dCoefficient === undefined ||
      positionOffset === undefined || mode === undefined
    ) {
      return null;
    }

    return {
      id,
      baudRateCode,
      minAngleLimit,
      maxAngleLimit,
      pCoefficient,
      iCoefficient,
      dCoefficient,
      maxTorque,
      positionOffset,
      mode
    };
  }

  function toDraft(configuration: ServoConfiguration): ServoConfigurationDraft {
    return {
      id: String(configuration.id),
      baudRateCode: String(configuration.baudRateCode),
      minAngleLimit: String(configuration.minAngleLimit),
      maxAngleLimit: String(configuration.maxAngleLimit),
      pCoefficient: String(configuration.pCoefficient),
      iCoefficient: String(configuration.iCoefficient),
      dCoefficient: String(configuration.dCoefficient),
      maxTorque: String(configuration.maxTorque),
      positionOffset: String(configuration.positionOffset),
      mode: String(configuration.mode)
    };
  }

  function isRegisterValue(value: unknown): value is RegisterValue {
    if (typeof value !== "object" || value === null) return false;
    const register = value as Record<string, unknown>;
    return typeof register.address === "number" &&
      Number.isInteger(register.address) &&
      register.address >= 0 &&
      register.address <= 255 &&
      typeof register.value === "number" &&
      Number.isInteger(register.value) &&
      register.value >= 0 &&
      register.value <= 255;
  }

  function isConfigurationResponse(value: unknown): value is ServoConfigurationResponse {
    if (typeof value !== "object" || value === null) return false;
    const response = value as Record<string, unknown>;
    return typeof response.ok === "boolean" &&
      typeof response.servo_id === "number" &&
      Number.isInteger(response.servo_id) &&
      response.servo_id >= 0 &&
      response.servo_id <= 253 &&
      typeof response.baud_rate_code === "number" &&
      Number.isInteger(response.baud_rate_code) &&
      response.baud_rate_code >= 0 &&
      response.baud_rate_code <= 7 &&
      typeof response.changed_field_count === "number" &&
      Number.isInteger(response.changed_field_count) &&
      response.changed_field_count >= 0 &&
      typeof response.identity_changed === "boolean" &&
      (response.error === undefined || typeof response.error === "string") &&
      (response.registers === undefined ||
        (Array.isArray(response.registers) && response.registers.every(isRegisterValue)));
  }

  function getErrorMessage(value: unknown): string | null {
    if (typeof value !== "object" || value === null) return null;
    const error = (value as Record<string, unknown>).error;
    return typeof error === "string" ? error : null;
  }

  function formatBaudRate(code: number): string {
    const option = SERVO_BAUD_RATES.find((item) => item.code === code);
    return option ? `${option.rate.toLocaleString()} baud` : `Unsupported code ${code}`;
  }

  function decodePositionOffset(encoded: number): number | null {
    if (!Number.isInteger(encoded) || encoded < 0 || encoded > MAX_POSITION_OFFSET) {
      return null;
    }

    const magnitude = encoded & POSITION_OFFSET_MAGNITUDE_MASK;
    return encoded & POSITION_OFFSET_SIGN_BIT ? -magnitude : magnitude;
  }

  function encodePositionOffset(offset: number): number | null {
    const magnitude = Math.abs(offset);
    if (!Number.isInteger(offset) || magnitude > MAX_SIGNED_POSITION_OFFSET) {
      return null;
    }

    return (offset < 0 ? POSITION_OFFSET_SIGN_BIT : 0) |
      (magnitude & POSITION_OFFSET_MAGNITUDE_MASK);
  }

  let savedConfiguration: ServoConfiguration | null = null;
  let draft = emptyDraft();
  let loadedServoId: number | null = null;
  let requestedServoId: number | null = null;
  let lastProcessedRegisters: RegisterValue[] | null = null;
  let draftChangedSinceLoad = false;
  let savingSection: "identity" | "settings" | null = null;
  let identityMessage = "";
  let settingsMessage = "";

  $: if (servoId !== loadedServoId) {
    loadedServoId = servoId;
    requestedServoId = null;
    lastProcessedRegisters = null;
    draftChangedSinceLoad = false;
    savedConfiguration = null;
    draft = emptyDraft();
    identityMessage = "";
    settingsMessage = "";
  }

  $: identityChanged = savedConfiguration !== null &&
    (Number(draft.id) !== savedConfiguration.id ||
      Number(draft.baudRateCode) !== savedConfiguration.baudRateCode);
  $: settingsChanged = savedConfiguration !== null &&
    (Number(draft.minAngleLimit) !== savedConfiguration.minAngleLimit ||
      Number(draft.maxAngleLimit) !== savedConfiguration.maxAngleLimit ||
      Number(draft.pCoefficient) !== savedConfiguration.pCoefficient ||
      Number(draft.iCoefficient) !== savedConfiguration.iCoefficient ||
      Number(draft.dCoefficient) !== savedConfiguration.dCoefficient ||
      Number(draft.maxTorque) !== savedConfiguration.maxTorque ||
      Number(draft.positionOffset) !== savedConfiguration.positionOffset ||
      Number(draft.mode) !== savedConfiguration.mode);
  $: if (
    connection === "Online" &&
    servoDetected &&
    requestedServoId !== servoId
  ) {
    requestedServoId = servoId;
    if (!eepromLoading) onRefreshEeprom(servoId);
  }

  $: if (eepromRegisters && eepromRegisters !== lastProcessedRegisters) {
    lastProcessedRegisters = eepromRegisters;
    const loaded = readConfiguration(eepromRegisters);
    if (loaded && !draftChangedSinceLoad) {
      savedConfiguration = loaded;
      draft = toDraft(loaded);
    }
  }

  function retryRead() {
    requestedServoId = servoId;
    onRefreshEeprom(servoId);
  }

  function applyResponse(result: ServoConfigurationResponse) {
    if (result.registers) {
      const loaded = readConfiguration(result.registers);
      if (loaded) {
        savedConfiguration = loaded;
        draft = toDraft(loaded);
        draftChangedSinceLoad = false;
        lastProcessedRegisters = result.registers;
      }
    }
    if (result.identity_changed && result.servo_id !== servoId) {
      loadedServoId = result.servo_id;
      requestedServoId = null;
      onServoIdChange(result.servo_id);
    }
  }

  async function submitConfiguration(
    changes: Record<string, number>,
    section: "identity" | "settings"
  ) {
    savingSection = section;
    if (section === "identity") identityMessage = "";
    else settingsMessage = "";

    try {
      const response = await fetch("/api/servos/config", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ servo_id: servoId, ...changes })
      });
      const payload: unknown = await response.json();
      if (isConfigurationResponse(payload)) {
        if (payload.changed_field_count > 0 || payload.ok) applyResponse(payload);
      }
      if (!response.ok) {
        throw new Error(getErrorMessage(payload) || "Unable to save servo configuration.");
      }
      if (!isConfigurationResponse(payload)) {
        throw new Error("The device returned an invalid servo configuration response.");
      }

      const message = payload.changed_field_count === 0
        ? "The servo already has these values."
        : "Servo settings saved.";
      if (section === "identity") identityMessage = message;
      else settingsMessage = message;

      if (payload.changed_field_count > 0 && payload.servo_id === servoId) {
        onRefreshEeprom(servoId);
      }
    } catch (error) {
      const message = error instanceof Error ? error.message : "Unable to save servo configuration.";
      if (section === "identity") identityMessage = message;
      else settingsMessage = message;
    } finally {
      savingSection = null;
    }
  }

  async function saveIdentity(event: SubmitEvent) {
    event.preventDefault();
    if (!savedConfiguration || detectedServoCount !== 1 || !identityChanged) return;

    const nextId = Number(draft.id);
    const nextBaudCode = Number(draft.baudRateCode);
    const changes: Record<string, number> = {};
    const summary: string[] = [];
    if (nextId !== savedConfiguration.id) {
      changes.id = nextId;
      summary.push(`ID ${savedConfiguration.id} to ${nextId}`);
    }
    if (nextBaudCode !== savedConfiguration.baudRateCode) {
      changes.baud_rate_code = nextBaudCode;
      summary.push(
        `baud rate ${formatBaudRate(savedConfiguration.baudRateCode)} to ${formatBaudRate(nextBaudCode)}`
      );
    }
    if (Object.keys(changes).length === 0) return;
    if (!window.confirm(
      `Change ${summary.join(" and ")} for Servo ${servoId}? The controller baud rate will follow any baud change, and the servos will be rescanned.`
    )) {
      return;
    }
    await submitConfiguration(changes, "identity");
  }

  async function saveSettings(event: SubmitEvent) {
    event.preventDefault();
    if (!savedConfiguration || !settingsChanged) return;

    const nextMinAngle = Number(draft.minAngleLimit);
    const nextMaxAngle = Number(draft.maxAngleLimit);
    if (nextMinAngle > nextMaxAngle) {
      settingsMessage = "Minimum angle limit cannot exceed maximum angle limit.";
      return;
    }

    const changes: Record<string, number> = {};
    if (nextMinAngle !== savedConfiguration.minAngleLimit) {
      changes.min_angle_limit = nextMinAngle;
    }
    if (nextMaxAngle !== savedConfiguration.maxAngleLimit) {
      changes.max_angle_limit = nextMaxAngle;
    }
    const nextP = Number(draft.pCoefficient);
    if (nextP !== savedConfiguration.pCoefficient) {
      changes.p_coefficient = nextP;
    }
    const nextI = Number(draft.iCoefficient);
    if (nextI !== savedConfiguration.iCoefficient) {
      changes.i_coefficient = nextI;
    }
    const nextD = Number(draft.dCoefficient);
    if (nextD !== savedConfiguration.dCoefficient) {
      changes.d_coefficient = nextD;
    }
    const nextMaxTorque = Number(draft.maxTorque);
    if (nextMaxTorque !== savedConfiguration.maxTorque) {
      changes.max_torque = nextMaxTorque;
    }
    const nextPositionOffset = Number(draft.positionOffset);
    if (nextPositionOffset !== savedConfiguration.positionOffset) {
      changes.position_offset = nextPositionOffset;
    }
    const nextMode = Number(draft.mode);
    if (nextMode !== savedConfiguration.mode) {
      changes.mode = nextMode;
    }
    if (Object.keys(changes).length === 0) return;
    await submitConfiguration(changes, "settings");
  }

  function setCurrentPositionAsAngleLimit(limit: "minAngleLimit" | "maxAngleLimit") {
    if (!canSetCurrentPosition || !servo?.telemetry_valid) return;

    const position = servo.position;
    if (!Number.isInteger(position) || position < 0 || position > 4095) {
      settingsMessage = "Cannot set angle limit: the current servo position is outside 0 to 4095.";
      return;
    }

    draft[limit] = String(position);
    draftChangedSinceLoad = true;
    const label = limit === "minAngleLimit" ? "Minimum" : "Maximum";
    settingsMessage = `${label} angle limit set to ${position}. Save to write it to the servo.`;
  }

  function setCenter() {
    if (!savedConfiguration || !servo?.telemetry_valid) return;

    const currentOffset = decodePositionOffset(savedConfiguration.positionOffset);
    if (currentOffset === null) {
      settingsMessage = "The current position offset is not a valid encoded value.";
      return;
    }

    const rawPosition = servo.position + currentOffset;
    if (rawPosition < 0 || rawPosition > 4095) {
      settingsMessage = "Cannot set center: the current encoder position is outside 0 to 4095.";
      return;
    }

    const nextOffset = rawPosition - POSITION_CENTER;
    const encodedOffset = encodePositionOffset(nextOffset);
    if (encodedOffset === null) {
      settingsMessage = "Cannot encode the offset needed to set this position as center.";
      return;
    }

    draft.positionOffset = String(encodedOffset);
    draftChangedSinceLoad = true;
    settingsMessage =
      `Draft offset set to ${encodedOffset} (signed ${nextOffset}). Save to write it to the servo.`;
  }

  $: identityReadOnly = detectedServoCount !== 1;
  $: canSave = connection === "Online" && savedConfiguration !== null &&
    savingSection === null && !eepromLoading;
  $: canSetCurrentPosition = connection === "Online" &&
    savedConfiguration !== null &&
    servo?.telemetry_valid === true &&
    !servo.moving &&
    savingSection === null &&
    !eepromLoading;
  $: canSetCenter = canSetCurrentPosition && savedConfiguration?.mode === 0;
</script>

{#if eepromLoading && !savedConfiguration}
  <p class="register-message" role="status">Reading servo configuration...</p>
{:else if eepromError}
  <p class="register-error" role="alert">{eepromError}</p>
  <button class="text-button" type="button" onclick={retryRead} disabled={connection !== "Online"}>
    Retry EEPROM read
  </button>
{:else if !savedConfiguration}
  <p class="register-message" role="status">
    {servoDetected ? "Waiting for EEPROM configuration..." : "Waiting for servo detection..."}
  </p>
{/if}

<div class="servo-config-grid">
  <div class="servo-config-sidebar">
    <section class="servo-config-card" aria-labelledby="servo-live-heading">
      <div class="section-heading">
        <p class="eyebrow">01 / Live telemetry</p>
        <h3 id="servo-live-heading">Live status</h3>
      </div>
      <dl class="servo-values">
        <div>
          <dt>Position</dt>
          <dd>{servo && servo.telemetry_valid ? servo.position : "--"}</dd>
        </div>
        <div>
          <dt>Speed</dt>
          <dd>{servo && servo.telemetry_valid ? servo.speed : "--"}</dd>
        </div>
        <div>
          <dt>Torque</dt>
          <dd>
            {servo && servo.telemetry_valid
              ? (servo.torque_enabled ? "Enabled" : "Disabled")
              : "--"}
          </dd>
        </div>
        <div>
          <dt>Moving</dt>
          <dd>
            {servo && servo.telemetry_valid
              ? (servo.moving ? "Yes" : "No")
              : "--"}
          </dd>
        </div>
      </dl>
    </section>

    <section class="servo-config-card" aria-labelledby="servo-identity-heading">
      <div class="section-heading">
        <p class="eyebrow">02 / Identity</p>
        <h3 id="servo-identity-heading">ID &amp; baud rate</h3>
      </div>
      <form class="settings-form" onsubmit={saveIdentity} oninput={() => draftChangedSinceLoad = true}>
        <div class="servo-config-fields">
          <label class="field">
            <span>Servo ID</span>
            <input
              bind:value={draft.id}
              type="number"
              min="0"
              max="253"
              step="1"
              required
              readonly={identityReadOnly}
              disabled={!savedConfiguration || savingSection !== null || eepromLoading}
            />
          </label>
          <label class="field">
            <span>Servo baud rate</span>
            {#if identityReadOnly}
              <input
                type="text"
                value={savedConfiguration ? formatBaudRate(savedConfiguration.baudRateCode) : ""}
                readonly
                disabled={!savedConfiguration || savingSection !== null || eepromLoading}
              />
            {:else}
              <select
                bind:value={draft.baudRateCode}
                required
                disabled={!savedConfiguration || savingSection !== null || eepromLoading}
              >
                {#if savedConfiguration && !SERVO_BAUD_RATES.some((item) => item.code === savedConfiguration?.baudRateCode)}
                  <option value={String(savedConfiguration.baudRateCode)}>
                    Unsupported code {savedConfiguration.baudRateCode}
                  </option>
                {/if}
                {#each SERVO_BAUD_RATES as option}
                  <option value={String(option.code)}>{option.rate.toLocaleString()} baud</option>
                {/each}
              </select>
            {/if}
          </label>
        </div>
        {#if detectedServoCount > 1}
          <p class="field-caption">
            ID and baud rate are read-only while multiple servos are connected. Connect one servo to change either value safely.
          </p>
        {/if}
        <div class="form-actions">
          <button
            class="primary-button"
            type="submit"
            disabled={!canSave || identityReadOnly || !identityChanged}
          >
            Save
          </button>
          {#if identityMessage}<p class="form-message" role="status">{identityMessage}</p>{/if}
        </div>
      </form>
    </section>
  </div>

  <section class="servo-config-card" aria-labelledby="servo-motion-heading">
    <div class="section-heading">
      <p class="eyebrow">03 / Motion and tuning</p>
      <h3 id="servo-motion-heading">EEPROM settings</h3>
    </div>
    <form class="settings-form" onsubmit={saveSettings} oninput={() => draftChangedSinceLoad = true}>
      <section class="servo-config-section" aria-labelledby="servo-limit-heading">
        <h4 id="servo-limit-heading">Limit</h4>
        <div class="servo-config-fields">
          <div class="servo-config-field-group">
            <div class="servo-config-field-control">
              <label class="field" for={`servo-min-angle-limit-${servoId}`}>Min angle limit</label>
              <div class="servo-config-input-with-action">
                <input id={`servo-min-angle-limit-${servoId}`} bind:value={draft.minAngleLimit} type="number"
                  min="0" max="4095" step="1" required
                  disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
                <button
                  class="servo-config-icon-button"
                  type="button"
                  aria-label="Set minimum angle limit to current position"
                  title="Use the current stationary position as the minimum angle limit."
                  disabled={!canSetCurrentPosition}
                  onclick={() => setCurrentPositionAsAngleLimit("minAngleLimit")}
                >
                  <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                    <circle cx="12" cy="12" r="6" />
                    <path d="M12 2v3m0 14v3M2 12h3m14 0h3" />
                  </svg>
                </button>
              </div>
            </div>
            <input class="servo-config-slider" bind:value={draft.minAngleLimit} type="range"
              min="0" max="4095" step="1" aria-label="Min angle limit slider"
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </div>
          <div class="servo-config-field-group">
            <div class="servo-config-field-control">
              <label class="field" for={`servo-max-angle-limit-${servoId}`}>Max angle limit</label>
              <div class="servo-config-input-with-action">
                <input id={`servo-max-angle-limit-${servoId}`} bind:value={draft.maxAngleLimit} type="number"
                  min="0" max="4095" step="1" required
                  disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
                <button
                  class="servo-config-icon-button"
                  type="button"
                  aria-label="Set maximum angle limit to current position"
                  title="Use the current stationary position as the maximum angle limit."
                  disabled={!canSetCurrentPosition}
                  onclick={() => setCurrentPositionAsAngleLimit("maxAngleLimit")}
                >
                  <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                    <circle cx="12" cy="12" r="6" />
                    <path d="M12 2v3m0 14v3M2 12h3m14 0h3" />
                  </svg>
                </button>
              </div>
            </div>
            <input class="servo-config-slider" bind:value={draft.maxAngleLimit} type="range"
              min="0" max="4095" step="1" aria-label="Max angle limit slider"
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </div>
          <div class="servo-config-field-group">
            <div class="servo-config-field-control">
              <label class="field" for={`servo-position-offset-${servoId}`}>Position offset</label>
              <div class="servo-config-input-with-action">
                <input id={`servo-position-offset-${servoId}`} bind:value={draft.positionOffset} type="number"
                  min="0" max={MAX_POSITION_OFFSET} step="1" required
                  disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
                <button
                  class="servo-config-icon-button"
                  type="button"
                  aria-label="Set current position as center"
                  title="Use the current stationary position as position 2048."
                  disabled={!canSetCenter}
                  onclick={setCenter}
                >
                  <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                    <circle cx="12" cy="12" r="6" />
                    <path d="M12 2v3m0 14v3M2 12h3m14 0h3" />
                  </svg>
                </button>
              </div>
            </div>
            <input class="servo-config-slider" bind:value={draft.positionOffset} type="range"
              min="0" max={MAX_POSITION_OFFSET} step="1" aria-label="Position offset slider"
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </div>
        </div>
      </section>
      <section class="servo-config-section" aria-labelledby="servo-pid-heading">
        <h4 id="servo-pid-heading">PID</h4>
        <div class="servo-config-fields">
          <label class="field">
            <span>P coefficient</span>
            <input bind:value={draft.pCoefficient} type="number" min="0" max="255" step="1" required
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </label>
          <label class="field">
            <span>I coefficient</span>
            <input bind:value={draft.iCoefficient} type="number" min="0" max="255" step="1" required
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </label>
          <label class="field">
            <span>D coefficient</span>
            <input bind:value={draft.dCoefficient} type="number" min="0" max="255" step="1" required
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </label>
        </div>
      </section>
      <section class="servo-config-section" aria-labelledby="servo-torque-heading">
        <h4 id="servo-torque-heading">Torque</h4>
        <div class="servo-config-fields">
          <div class="servo-config-field-group">
            <label class="field">
              <span>Max torque</span>
              <input bind:value={draft.maxTorque} type="number" min="0" max="1000" step="1" required
                disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
            </label>
            <input class="servo-config-slider" bind:value={draft.maxTorque} type="range"
              min="0" max="1000" step="1" aria-label="Max torque slider"
              disabled={!savedConfiguration || savingSection !== null || eepromLoading} />
          </div>
        </div>
      </section>
      <section class="servo-config-section" aria-labelledby="servo-mode-heading">
        <h4 id="servo-mode-heading">Mode</h4>
        <label class="field">
          <span>Operating mode</span>
          <select
            bind:value={draft.mode}
            required
            disabled={!savedConfiguration || savingSection !== null || eepromLoading}
          >
            {#if savedConfiguration && !SERVO_MODES.some((option) => option.value === savedConfiguration?.mode)}
              <option value={String(savedConfiguration.mode)}>
                Unsupported code {savedConfiguration.mode}
              </option>
            {/if}
            {#each SERVO_MODES as option}
              <option value={String(option.value)}>{option.label}</option>
            {/each}
          </select>
        </label>
      </section>
      <p class="field-caption">
        The servo must be stationary to save EEPROM values.
      </p>
      <div class="form-actions">
        <button
          class="primary-button"
          type="submit"
          disabled={!canSave || !settingsChanged}
        >
          Save
        </button>
        {#if settingsMessage}<p class="form-message" role="status">{settingsMessage}</p>{/if}
      </div>
    </form>
  </section>
</div>
