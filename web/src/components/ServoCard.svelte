<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";
  import type { ConnectionState, ServoTelemetry } from "../lib/device-types";

  export let servo: ServoTelemetry;
  export let connection: ConnectionState = "Offline";
  export let showControls = false;
  export let compactTelemetry = false;
  export let onOpenConfig: ((servoId: number) => void) | undefined = undefined;

  const MAX_POSITION = 4095;
  const CENTER_POSITION = 2048;
  const MAX_SPEED = 4095;
  const MAX_ACCELERATION = 254;

  let goalPosition = "";
  let speed = "0";
  let acceleration = "0";
  let controlsInitialized = false;
  let pendingCommand: "torque" | "position" | null = null;
  let commandError = "";
  let commandSuccess = "";

  $: controlsAvailable =
    connection === "Online" &&
    servo.telemetry_valid &&
    pendingCommand === null;

  $: initializeControlValues(servo);

  function openConfig(event: MouseEvent) {
    event.preventDefault();
    onOpenConfig?.(servo.id);
  }

  function readRamWord(state: ServoTelemetry, address: number): number | undefined {
    const offset = address - 0x28;
    const lowHex = state.ram_registers_hex.slice(offset * 2, offset * 2 + 2);
    const highHex = state.ram_registers_hex.slice(offset * 2 + 2, offset * 2 + 4);
    if (offset < 0 || lowHex.length !== 2 || highHex.length !== 2) {
      return undefined;
    }

    const low = Number.parseInt(lowHex, 16);
    const high = Number.parseInt(highHex, 16);
    return Number.isNaN(low) || Number.isNaN(high) ? undefined : low | (high << 8);
  }

  function initializeControlValues(state: ServoTelemetry) {
    if (controlsInitialized || !state.telemetry_valid) {
      return;
    }

    goalPosition = String(Math.max(0, Math.min(MAX_POSITION, state.position)));
    const currentSpeed = readRamWord(state, 46);
    const currentAcceleration = readRamWord(state, 41);
    speed = String(currentSpeed !== undefined && currentSpeed <= MAX_SPEED ? currentSpeed : 0);
    acceleration = String(
      currentAcceleration !== undefined && currentAcceleration <= MAX_ACCELERATION
        ? currentAcceleration
        : 0
    );
    controlsInitialized = true;
  }

  function clearCommandMessage() {
    commandError = "";
    commandSuccess = "";
  }

  function setGoalPosition(position: number) {
    goalPosition = String(Math.max(0, Math.min(MAX_POSITION, Math.round(position))));
    clearCommandMessage();
  }

  function adjustGoalPosition(delta: number) {
    const currentPosition = Number(goalPosition);
    const currentIsValid =
      Number.isInteger(currentPosition) &&
      currentPosition >= 0 &&
      currentPosition <= MAX_POSITION;
    const basePosition = currentIsValid ? currentPosition : servo.position;
    setGoalPosition(basePosition + delta);
  }

  function isRecord(value: unknown): value is Record<string, unknown> {
    return typeof value === "object" && value !== null;
  }

  async function postServoCommand(
    path: string,
    body: Record<string, number | boolean>
  ): Promise<void> {
    const response = await fetch(path, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body)
    });

    let payload: unknown;
    try {
      payload = await response.json();
    } catch {
      throw new Error(
        response.ok ? "Device returned an invalid response." : `Request failed (${response.status}).`
      );
    }

    const succeeded = isRecord(payload) && payload.ok === true;
    if (!response.ok || !succeeded) {
      const errorMessage =
        isRecord(payload) && typeof payload.error === "string" ? payload.error : undefined;
      throw new Error(errorMessage ?? `Request failed (${response.status}).`);
    }
  }

  async function toggleTorque() {
    if (!controlsAvailable) {
      return;
    }

    clearCommandMessage();
    pendingCommand = "torque";
    try {
      await postServoCommand("/api/servos/torque", {
        servo_id: servo.id,
        enabled: !servo.torque_enabled
      });
      commandSuccess = "Torque command sent.";
    } catch (error) {
      commandError = error instanceof Error ? error.message : "Unable to update torque.";
    } finally {
      pendingCommand = null;
    }
  }

  async function submitPosition(event: SubmitEvent) {
    event.preventDefault();
    if (!controlsAvailable) {
      return;
    }

    const goal = Number(goalPosition);
    const targetSpeed = Number(speed);
    const targetAcceleration = Number(acceleration);
    if (
      !Number.isInteger(goal) ||
      goal < 0 ||
      goal > MAX_POSITION ||
      !Number.isInteger(targetSpeed) ||
      targetSpeed < 0 ||
      targetSpeed > MAX_SPEED ||
      !Number.isInteger(targetAcceleration) ||
      targetAcceleration < 0 ||
      targetAcceleration > MAX_ACCELERATION
    ) {
      commandError = "Enter valid position, speed, and acceleration values.";
      commandSuccess = "";
      return;
    }

    clearCommandMessage();
    pendingCommand = "position";
    try {
      await postServoCommand("/api/servos/position", {
        servo_id: servo.id,
        goal_position: goal,
        speed: targetSpeed,
        acceleration: targetAcceleration
      });
      commandSuccess = "Position command sent.";
    } catch (error) {
      commandError = error instanceof Error ? error.message : "Unable to send position command.";
    } finally {
      pendingCommand = null;
    }
  }
</script>

<article class="servo-card">
  <div class="servo-card-heading">
    <div>
      <h4>
        Servo {servo.id}
        {#if compactTelemetry && servo.telemetry_valid && servo.moving}
          <span class="servo-moving-indicator" role="img" aria-label="Servo is moving" title="Moving">
            <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
              <path d="M4 8h3M2 12h5M4 16h3" />
              <path d="M11 5l7 7-7 7v-4H8V9h3V5z" />
            </svg>
          </span>
        {/if}
      </h4>
      <p>{servo.model_valid ? `Model ${servo.model_h}.${servo.model_l}` : "Model unavailable"}</p>
    </div>
    <div class="servo-card-actions">
      {#if !compactTelemetry}
        <span class:telemetry-online={servo.telemetry_valid} class="telemetry-indicator">
          {servo.telemetry_valid ? "Live" : "No telemetry"}
        </span>
      {/if}
      {#if onOpenConfig}
        <a
          class="servo-config-button"
          href={`/servos/${servo.id}`}
          aria-label={`Configure servo ${servo.id}`}
          title={`Configure servo ${servo.id}`}
          onclick={openConfig}
        >
          <MaterialIcon name="settings" />
        </a>
      {/if}
    </div>
  </div>
  <dl class="servo-values">
    <div><dt>Position</dt><dd>{servo.telemetry_valid ? servo.position : "--"}</dd></div>
    <div><dt>Speed</dt><dd>{servo.telemetry_valid ? servo.speed : "--"}</dd></div>
    <div><dt>Load</dt><dd>{servo.telemetry_valid ? servo.load : "--"}</dd></div>
    <div><dt>Current</dt><dd>{servo.telemetry_valid ? `${(servo.current * 6.5).toFixed(1)} mA` : "--"}</dd></div>
    {#if !compactTelemetry}
      <div><dt>Voltage</dt><dd>{servo.telemetry_valid ? `${(servo.voltage / 10).toFixed(1)} V` : "--"}</dd></div>
      <div><dt>Temperature</dt><dd>{servo.telemetry_valid ? `${servo.temperature} °C` : "--"}</dd></div>
      <div><dt>Torque</dt><dd>{servo.telemetry_valid ? (servo.torque_enabled ? "Enabled" : "Disabled") : "--"}</dd></div>
      <div><dt>Moving</dt><dd>{servo.telemetry_valid ? (servo.moving ? "Yes" : "No") : "--"}</dd></div>
    {/if}
  </dl>

  {#if showControls}
    <section class="servo-controls" aria-label={`Controls for servo ${servo.id}`}>
    <div class="servo-torque-control">
      <span class="servo-control-label">Torque</span>
      <button
        class="servo-torque-switch"
        type="button"
        role="switch"
        aria-checked={servo.torque_enabled}
        aria-label={`Set servo ${servo.id} torque ${servo.torque_enabled ? "off" : "on"}`}
        disabled={!controlsAvailable}
        onclick={toggleTorque}
      >
        <span class="servo-toggle-track" aria-hidden="true"></span>
        <span>
          {pendingCommand === "torque"
            ? "Updating..."
            : servo.torque_enabled
              ? "Enabled"
              : "Disabled"}
        </span>
      </button>
    </div>

    <form class="servo-control-form" onsubmit={submitPosition} oninput={clearCommandMessage}>
      <div class="servo-control-heading">
        <h5>Goal position</h5>
        <span>0-4095 ticks</span>
      </div>
      <div class="servo-control-field">
        <label for={`goal-position-${servo.id}`}>Position</label>
        <div class="servo-position-input-row">
          <input
            id={`goal-position-${servo.id}`}
            type="number"
            min="0"
            max={MAX_POSITION}
            step="1"
            bind:value={goalPosition}
            required
            disabled={!controlsAvailable}
            aria-label={`Exact goal position for servo ${servo.id}`}
          />
          <div class="servo-position-buttons" role="group" aria-label={`Adjust goal position for servo ${servo.id}`}>
            <button
              class="servo-position-button"
              type="button"
              title="Decrease by 10"
              aria-label={`Decrease servo ${servo.id} goal position by 10`}
              disabled={!controlsAvailable}
              onclick={() => adjustGoalPosition(-10)}
            ><span aria-hidden="true">−10</span></button>
            <button
              class="servo-position-button"
              type="button"
              title="Center position"
              aria-label={`Set servo ${servo.id} goal position to center`}
              disabled={!controlsAvailable}
              onclick={() => setGoalPosition(CENTER_POSITION)}
            >
              <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                <circle cx="12" cy="12" r="6" />
                <path d="M12 2v3m0 14v3M2 12h3m14 0h3" />
              </svg>
            </button>
            <button
              class="servo-position-button"
              type="button"
              title="Increase by 10"
              aria-label={`Increase servo ${servo.id} goal position by 10`}
              disabled={!controlsAvailable}
              onclick={() => adjustGoalPosition(10)}
            ><span aria-hidden="true">+10</span></button>
          </div>
        </div>
      </div>
      <input
        class="servo-position-slider"
        type="range"
        min="0"
        max={MAX_POSITION}
        step="1"
        bind:value={goalPosition}
        disabled={!controlsAvailable}
        aria-label={`Goal position slider for servo ${servo.id}`}
      />
      <div class="servo-control-settings">
        <label class="servo-control-field">
          <span>Speed (0 = max)</span>
          <input
            type="number"
            min="0"
            max={MAX_SPEED}
            step="1"
            bind:value={speed}
            required
            disabled={!controlsAvailable}
            aria-label={`Goal speed for servo ${servo.id}`}
          />
        </label>
        <label class="servo-control-field">
          <span>Acceleration (0 = max)</span>
          <input
            type="number"
            min="0"
            max={MAX_ACCELERATION}
            step="1"
            bind:value={acceleration}
            required
            disabled={!controlsAvailable}
            aria-label={`Goal acceleration for servo ${servo.id}`}
          />
        </label>
      </div>
      <button class="servo-command-button" type="submit" disabled={!controlsAvailable}>
        {pendingCommand === "position" ? "Sending..." : "Move to position"}
      </button>
    </form>

    {#if commandError}
      <p class="servo-control-message servo-control-error" role="alert">{commandError}</p>
    {:else if commandSuccess}
      <p class="servo-control-message" role="status">{commandSuccess}</p>
    {/if}
    </section>
  {/if}
</article>
