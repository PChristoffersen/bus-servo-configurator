<script lang="ts">
  import MaterialIcon, { type MaterialIconName } from "./MaterialIcon.svelte";
  import ServoPositionGraphic from "./ServoPositionGraphic.svelte";
  import HistoryChart from "./HistoryChart.svelte";
  import { HISTORY_AXES, historyMaxGapMs, telemetryHistory } from "../lib/telemetry-history";
  import type { ConnectionState, ServoTelemetry, SniffedField } from "../lib/device-types";

  export let servo: ServoTelemetry;
  export let connection: ConnectionState = "Offline";
  export let showControls = false;
  export let compactTelemetry = false;
  export let showPositionGraphic = false;
  export let onOpenConfig: ((servoId: number) => void) | undefined = undefined;

  const MAX_POSITION = 4095;
  const POSITION_MODE = 0;
  const CONSTANT_SPEED_MODE = 1;
  const PWM_MODE = 2;
  const STEP_MODE = 3;
  const CENTER_POSITION = 2048;
  const MAX_SPEED = 4095;
  const MAX_ACCELERATION = 254;
  const MIN_CONSTANT_SPEED = 10;
  const MAX_MOTOR_SPEED = 9999;
  const SPEED_SLIDER_MAX = 1000;
  const MIN_PWM_SPEED = 50;
  const MAX_PWM_SPEED = 1000;
  const MAX_STEP_COUNT = 32767;
  const SNIFF_STALE_MS = 10000;
  const STATUS_FLAGS: { bit: number; label: string; icon: MaterialIconName }[] = [
    { bit: 1, label: "Voltage out of range", icon: "battery_alert" },
    { bit: 2, label: "Magnetic encoder error", icon: "sensors_off" },
    { bit: 4, label: "Overheating", icon: "device_thermostat" },
    { bit: 8, label: "Overcurrent", icon: "electric_bolt" },
    { bit: 16, label: "Angle error", icon: "rotate_right" },
    { bit: 32, label: "Overload", icon: "weight" }
  ];

  type FieldState = "live" | "stale" | "none";

  function fieldState(state: ServoTelemetry, field: SniffedField): FieldState {
    if (!state.sniffed) return state.telemetry_valid ? "live" : "none";
    const age = state.field_age_ms?.[field];
    if (age === undefined) return "none";
    return age > SNIFF_STALE_MS ? "stale" : "live";
  }

  function sniffedIndicator(state: ServoTelemetry): { label: string; live: boolean } {
    if (state.last_seen_age_ms === undefined) return { label: "Waiting for traffic", live: false };
    return state.last_seen_age_ms > SNIFF_STALE_MS
      ? { label: "Stale", live: false }
      : { label: "Sniffed", live: true };
  }

  const SPARKLINE_WINDOW_MS = 60_000;
  $: history = $telemetryHistory.servos.get(servo.id);
  $: historyEndMs = $telemetryHistory.nowMs;
  /* The Status page shows all recorded values; the compact Servos page only position. */
  $: sparklineFields = [
    { key: "position" as const, label: "Position", format: (value: number) => String(value) },
    ...(compactTelemetry ? [] : [
      { key: "load" as const, label: "Load", format: (value: number) => `${(value / 10).toFixed(1)} %` },
      { key: "current" as const, label: "Current", format: (value: number) => `${(value * 6.5).toFixed(0)} mA` }
    ])
  ];

  $: positionState = fieldState(servo, "position");
  $: speedState = fieldState(servo, "speed");
  $: loadState = fieldState(servo, "load");
  $: currentState = fieldState(servo, "current");
  $: voltageState = fieldState(servo, "voltage");
  $: temperatureState = fieldState(servo, "temperature");
  $: torqueState = fieldState(servo, "torque_enabled");
  $: movingState = fieldState(servo, "moving");
  $: statusState = fieldState(servo, "status");
  $: activeFlags = statusState === "none"
    ? []
    : STATUS_FLAGS.filter((flag) => ((servo.status_flags ?? 0) & flag.bit) !== 0);
  $: indicator = servo.sniffed
    ? sniffedIndicator(servo)
    : { label: servo.telemetry_valid ? "Live" : "No telemetry", live: servo.telemetry_valid };

  let goalPosition = "";
  let speed = "0";
  let acceleration = "0";
  let motorSpeed = "0";
  let stepCount = "0";
  let controlsInitialized = false;
  let pendingCommand: "torque" | "position" | "speed" | "step" | null = null;
  let commandError = "";
  let commandSuccess = "";

  $: commandAvailable = connection === "Online" && pendingCommand === null;
  $: controlsAvailable =
    commandAvailable && servo.telemetry_valid;
  $: positionControlsAvailable =
    controlsAvailable &&
    servo.mode_valid === true &&
    servo.mode === POSITION_MODE;
  $: motorControlsAvailable =
    controlsAvailable &&
    servo.mode_valid === true &&
    (servo.mode === CONSTANT_SPEED_MODE || servo.mode === PWM_MODE);
  $: stopControlsAvailable =
    commandAvailable &&
    servo.mode_valid === true &&
    (servo.mode === CONSTANT_SPEED_MODE || servo.mode === PWM_MODE);
  $: stepControlsAvailable =
    controlsAvailable &&
    servo.mode_valid === true &&
    servo.mode === STEP_MODE;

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
    if (!positionControlsAvailable) {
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

  async function submitMotorSpeed(event: SubmitEvent) {
    event.preventDefault();
    if (!motorControlsAvailable) {
      return;
    }

    const speedCommand = Number(motorSpeed);
    const isPwmMode = servo.mode === PWM_MODE;
    const minimumSpeed = isPwmMode ? MIN_PWM_SPEED : MIN_CONSTANT_SPEED;
    const maximumSpeed = isPwmMode ? MAX_PWM_SPEED : MAX_MOTOR_SPEED;
    if (
      !Number.isInteger(speedCommand) ||
      speedCommand === 0 ||
      Math.abs(speedCommand) < minimumSpeed ||
      Math.abs(speedCommand) > maximumSpeed
    ) {
      commandError = isPwmMode
        ? "Enter a PWM speed from 50 to 1000 in either direction; use Stop to stop the motor."
        : "Enter a speed from 10 to 9999 in either direction; use Stop to stop the motor.";
      commandSuccess = "";
      return;
    }

    await sendMotorSpeed(speedCommand, false);
  }

  function constantSpeedToSlider(speedValue: number): number {
    if (!Number.isInteger(speedValue) || speedValue === 0) {
      return 0;
    }

    const magnitude = Math.min(
      MAX_MOTOR_SPEED,
      Math.max(MIN_CONSTANT_SPEED, Math.abs(speedValue))
    );
    const sliderMagnitude =
      1 +
      Math.round(
        ((magnitude - MIN_CONSTANT_SPEED) * (SPEED_SLIDER_MAX - 1)) /
          (MAX_MOTOR_SPEED - MIN_CONSTANT_SPEED)
      );
    return Math.sign(speedValue) * sliderMagnitude;
  }

  function updateConstantSpeedFromSlider(event: Event) {
    const input = event.currentTarget;
    if (!(input instanceof HTMLInputElement)) {
      return;
    }

    const sliderValue = Number(input.value);
    if (sliderValue === 0) {
      motorSpeed = "0";
      return;
    }

    const magnitude =
      MIN_CONSTANT_SPEED +
      Math.round(
        ((Math.abs(sliderValue) - 1) * (MAX_MOTOR_SPEED - MIN_CONSTANT_SPEED)) /
          (SPEED_SLIDER_MAX - 1)
      );
    motorSpeed = String(Math.sign(sliderValue) * magnitude);
  }

  function setMotorSpeedToZero() {
    if (!motorControlsAvailable) {
      return;
    }

    motorSpeed = "0";
    clearCommandMessage();
  }

  async function stopMotor() {
    await sendMotorSpeed(0, true);
  }

  async function sendMotorSpeed(speedCommand: number, isStop: boolean) {
    if (isStop ? !stopControlsAvailable : !motorControlsAvailable) {
      return;
    }

    clearCommandMessage();
    pendingCommand = "speed";
    try {
      await postServoCommand("/api/servos/speed", {
        servo_id: servo.id,
        speed: speedCommand
      });
      commandSuccess = isStop ? "Motor stop command sent." : "Speed command sent.";
    } catch (error) {
      commandError = error instanceof Error ? error.message : "Unable to send speed command.";
    } finally {
      pendingCommand = null;
    }
  }

  async function submitStep(event: SubmitEvent) {
    event.preventDefault();
    if (!stepControlsAvailable) {
      return;
    }

    const steps = Number(stepCount);
    const targetSpeed = Number(speed);
    const targetAcceleration = Number(acceleration);
    if (
      !Number.isInteger(steps) ||
      steps < -MAX_STEP_COUNT ||
      steps > MAX_STEP_COUNT ||
      !Number.isInteger(targetSpeed) ||
      targetSpeed < 0 ||
      targetSpeed > MAX_SPEED ||
      !Number.isInteger(targetAcceleration) ||
      targetAcceleration < 0 ||
      targetAcceleration > MAX_ACCELERATION
    ) {
      commandError = "Enter valid step count, speed, and acceleration values.";
      commandSuccess = "";
      return;
    }

    clearCommandMessage();
    pendingCommand = "step";
    try {
      await postServoCommand("/api/servos/step", {
        servo_id: servo.id,
        step_count: steps,
        speed: targetSpeed,
        acceleration: targetAcceleration
      });
      commandSuccess = "Step command sent.";
    } catch (error) {
      commandError = error instanceof Error ? error.message : "Unable to send step command.";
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
      {#if activeFlags.length > 0}
        <ul class="servo-faults" class:stale={statusState === "stale"} aria-label="Servo errors">
          {#each activeFlags as flag (flag.bit)}
            <li title={flag.label} aria-label={flag.label}><MaterialIcon name={flag.icon} /></li>
          {/each}
        </ul>
      {/if}
      <p>{servo.model_valid ? `Model ${servo.model_h}.${servo.model_l}` : "Model unavailable"}</p>
    </div>
    <div class="servo-card-actions">
      {#if !compactTelemetry}
        <span class:telemetry-online={indicator.live} class="telemetry-indicator"
          title={servo.sniffed ? "Values are taken from replies to another controller's queries" : undefined}>
          {indicator.label}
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
  <div class="servo-telemetry-row" class:with-graphic={showPositionGraphic}>
    <dl class="servo-values">
      <div><dt>Position</dt><dd class:stale={positionState === "stale"}>{positionState !== "none" ? servo.position : "--"}</dd></div>
      <div><dt>Speed</dt><dd class:stale={speedState === "stale"}>{speedState !== "none" ? servo.speed : "--"}</dd></div>
      <div><dt>Load</dt><dd class:stale={loadState === "stale"}>{loadState !== "none" ? servo.load : "--"}</dd></div>
      <div><dt>Current</dt><dd class:stale={currentState === "stale"}>{currentState !== "none" ? `${(servo.current * 6.5).toFixed(1)} mA` : "--"}</dd></div>
      {#if !compactTelemetry}
        <div><dt>Voltage</dt><dd class:stale={voltageState === "stale"}>{voltageState !== "none" ? `${(servo.voltage / 10).toFixed(1)} V` : "--"}</dd></div>
        <div><dt>Temperature</dt><dd class:stale={temperatureState === "stale"}>{temperatureState !== "none" ? `${servo.temperature} °C` : "--"}</dd></div>
        <div><dt>Torque</dt><dd class:stale={torqueState === "stale"}>{torqueState !== "none" ? (servo.torque_enabled ? "Enabled" : "Disabled") : "--"}</dd></div>
        <div><dt>Moving</dt><dd class:stale={movingState === "stale"}>{movingState !== "none" ? (servo.moving ? "Yes" : "No") : "--"}</dd></div>
      {/if}
    </dl>
    {#if showPositionGraphic}
      <div class="servo-position-visual" class:servo-position-visual-large={!compactTelemetry}>
        <ServoPositionGraphic
          position={positionState !== "none" ? servo.position : null}
          label={`Servo ${servo.id} position`}
        />
      </div>
    {/if}
  </div>
  <div class="servo-card-sparklines">
    {#each sparklineFields as field (field.key)}
      <div class="servo-card-sparkline">
        <span>{field.label}</span>
        <HistoryChart
          sparkline={true}
          label={`Servo ${servo.id} ${field.label.toLowerCase()}, last 60 seconds`}
          times={history?.t ?? []}
          values={history?.[field.key] ?? []}
          startMs={historyEndMs - SPARKLINE_WINDOW_MS}
          endMs={historyEndMs}
          maxGapMs={historyMaxGapMs($telemetryHistory.intervalMs)}
          format={field.format}
          {...HISTORY_AXES[field.key]}
        />
      </div>
    {/each}
  </div>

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

      {#if servo.mode_valid !== true}
        <p class="servo-control-message servo-control-mode-message" role="status">
          Servo mode is unavailable. Motion controls are disabled.
        </p>
      {:else if servo.mode === POSITION_MODE}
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
                disabled={!positionControlsAvailable}
                aria-label={`Exact goal position for servo ${servo.id}`}
              />
              <div class="servo-position-buttons" role="group" aria-label={`Adjust goal position for servo ${servo.id}`}>
                <button
                  class="servo-position-button"
                  type="button"
                  title="Decrease by 10"
                  aria-label={`Decrease servo ${servo.id} goal position by 10`}
                  disabled={!positionControlsAvailable}
                  onclick={() => adjustGoalPosition(-10)}
                >
                  <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                    <path d="m15 18-6-6 6-6" />
                  </svg>
                </button>
                <button
                  class="servo-position-button"
                  type="button"
                  title="Center position"
                  aria-label={`Set servo ${servo.id} goal position to center`}
                  disabled={!positionControlsAvailable}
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
                  disabled={!positionControlsAvailable}
                  onclick={() => adjustGoalPosition(10)}
                >
                  <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                    <path d="m9 18 6-6-6-6" />
                  </svg>
                </button>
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
            disabled={!positionControlsAvailable}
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
                disabled={!positionControlsAvailable}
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
                disabled={!positionControlsAvailable}
                aria-label={`Goal acceleration for servo ${servo.id}`}
              />
            </label>
          </div>
          <button class="servo-command-button" type="submit" disabled={!positionControlsAvailable}>
            {pendingCommand === "position" ? "Sending..." : "Move to position"}
          </button>
        </form>
      {:else if servo.mode === CONSTANT_SPEED_MODE || servo.mode === PWM_MODE}
        <form class="servo-control-form" onsubmit={submitMotorSpeed} oninput={clearCommandMessage}>
          <div class="servo-control-heading">
            <h5>{servo.mode === CONSTANT_SPEED_MODE ? "Constant speed" : "PWM motor speed"}</h5>
            <span>
              {servo.mode === CONSTANT_SPEED_MODE
                ? `0 or ±${MIN_CONSTANT_SPEED}-${MAX_MOTOR_SPEED}`
                : `0 or ±${MIN_PWM_SPEED}-${MAX_PWM_SPEED}`}
            </span>
          </div>
          <div class="servo-control-field">
            <label for={`motor-speed-${servo.id}`}>Speed</label>
            <div class="servo-speed-input-row">
              <input
                id={`motor-speed-${servo.id}`}
                type="number"
                min={servo.mode === CONSTANT_SPEED_MODE ? -MAX_MOTOR_SPEED : -MAX_PWM_SPEED}
                max={servo.mode === CONSTANT_SPEED_MODE ? MAX_MOTOR_SPEED : MAX_PWM_SPEED}
                step="1"
                bind:value={motorSpeed}
                required
                disabled={!motorControlsAvailable}
                aria-label={`Speed for servo ${servo.id}`}
              />
              <button
                class="servo-speed-zero-button"
                type="button"
                title="Set speed to zero"
                aria-label={`Set servo ${servo.id} speed to zero`}
                disabled={!motorControlsAvailable}
                onclick={setMotorSpeedToZero}
              >
                <MaterialIcon name="stop_circle" />
              </button>
            </div>
          </div>
          {#if servo.mode === CONSTANT_SPEED_MODE}
            <div class="servo-control-field">
              <input
                class="servo-speed-slider"
                type="range"
                min={-SPEED_SLIDER_MAX}
                max={SPEED_SLIDER_MAX}
                step="1"
                value={constantSpeedToSlider(Number(motorSpeed))}
                disabled={!motorControlsAvailable}
                aria-label={`Constant speed slider for servo ${servo.id}`}
                oninput={updateConstantSpeedFromSlider}
              />
              <span class="servo-speed-range-labels" aria-hidden="true">
                <span>CCW</span><span>Stop</span><span>CW</span>
              </span>
            </div>
          {/if}
          <p class="servo-control-message servo-control-mode-message">
            {servo.mode === CONSTANT_SPEED_MODE
              ? "Positive runs clockwise; negative runs counter-clockwise."
              : "Positive runs counter-clockwise; negative runs clockwise."}
            Use Stop to halt the motor.
          </p>
          <div class="servo-command-actions">
            <button class="servo-command-button" type="submit" disabled={!motorControlsAvailable}>
              {pendingCommand === "speed" ? "Sending..." : "Run"}
            </button>
            <button
              class="servo-command-button servo-command-button-secondary"
              type="button"
              disabled={!stopControlsAvailable}
              onclick={stopMotor}
            >Stop</button>
          </div>
        </form>
      {:else if servo.mode === STEP_MODE}
        <form class="servo-control-form" onsubmit={submitStep} oninput={clearCommandMessage}>
          <div class="servo-control-heading">
            <h5>Relative step</h5>
            <span>±{MAX_STEP_COUNT} steps</span>
          </div>
          <label class="servo-control-field" for={`step-count-${servo.id}`}>
            <span>Step count</span>
            <input
              id={`step-count-${servo.id}`}
              type="number"
              min={-MAX_STEP_COUNT}
              max={MAX_STEP_COUNT}
              step="1"
              bind:value={stepCount}
              required
              disabled={!stepControlsAvailable}
              aria-label={`Relative step count for servo ${servo.id}`}
            />
          </label>
          <p class="servo-control-message servo-control-mode-message">
            Each command moves by this signed step count. Set both angle limits to 0 in servo settings.
          </p>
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
                disabled={!stepControlsAvailable}
                aria-label={`Step speed for servo ${servo.id}`}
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
                disabled={!stepControlsAvailable}
                aria-label={`Step acceleration for servo ${servo.id}`}
              />
            </label>
          </div>
          <button class="servo-command-button" type="submit" disabled={!stepControlsAvailable}>
            {pendingCommand === "step" ? "Sending..." : "Move by steps"}
          </button>
        </form>
      {:else}
        <p class="servo-control-message servo-control-mode-message" role="status">
          Servo mode {servo.mode} is unsupported. Motion controls are disabled.
        </p>
      {/if}

      {#if commandError}
        <p class="servo-control-message servo-control-error" role="alert">{commandError}</p>
      {:else if commandSuccess}
        <p class="servo-control-message" role="status">{commandSuccess}</p>
      {/if}
    </section>
  {/if}
</article>
