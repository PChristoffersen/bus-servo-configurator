<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";
  import type { ServoTelemetry } from "../lib/device-types";

  export let servo: ServoTelemetry;
  export let onOpenConfig: ((servoId: number) => void) | undefined = undefined;

  function openConfig(event: MouseEvent) {
    event.preventDefault();
    onOpenConfig?.(servo.id);
  }
</script>

<article class="servo-card">
  <div class="servo-card-heading">
    <div>
      <h4>Servo {servo.id}</h4>
      <p>{servo.model_valid ? `Model ${servo.model_h}.${servo.model_l}` : "Model unavailable"}</p>
    </div>
    <div class="servo-card-actions">
      <span class:telemetry-online={servo.telemetry_valid} class="telemetry-indicator">
        {servo.telemetry_valid ? "Live" : "No telemetry"}
      </span>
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
    <div><dt>Voltage</dt><dd>{servo.telemetry_valid ? `${(servo.voltage / 10).toFixed(1)} V` : "--"}</dd></div>
    <div><dt>Temperature</dt><dd>{servo.telemetry_valid ? `${servo.temperature} °C` : "--"}</dd></div>
    <div><dt>Torque</dt><dd>{servo.telemetry_valid ? (servo.torque_enabled ? "Enabled" : "Disabled") : "--"}</dd></div>
    <div><dt>Moving</dt><dd>{servo.telemetry_valid ? (servo.moving ? "Yes" : "No") : "--"}</dd></div>
  </dl>
</article>
