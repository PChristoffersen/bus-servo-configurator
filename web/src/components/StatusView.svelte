<script lang="ts">
  import type { ConnectionState, ServoTelemetry } from "../lib/device-types";

  export let uptimeMs: number | null;
  export let busRxBytesPerSecond: number | null;
  export let busTxBytesPerSecond: number | null;
  export let busUtilizationPercent: number | null;
  export let responseMs: number | null;
  export let servos: ServoTelemetry[];
  export let connection: ConnectionState;
  export let onRescan: () => void;

  function formatUptime(milliseconds: number | null): string {
    if (milliseconds === null) return "--";
    const seconds = Math.floor(milliseconds / 1000);
    const days = Math.floor(seconds / 86400);
    const hours = Math.floor((seconds % 86400) / 3600);
    const minutes = Math.floor((seconds % 3600) / 60);
    const remainder = seconds % 60;
    return days > 0
      ? `${days}d ${hours}h ${minutes}m`
      : `${hours}h ${minutes}m ${remainder}s`;
  }

  function formatByteRate(bytesPerSecond: number | null): string {
    if (bytesPerSecond === null) return "--";
    return bytesPerSecond >= 1024
      ? `${(bytesPerSecond / 1024).toFixed(1)} KB/s`
      : `${Math.round(bytesPerSecond)} B/s`;
  }

  function formatBusUtilization(percent: number | null): string {
    return percent === null ? "--" : `${percent.toFixed(1)}%`;
  }
</script>

<section class="servo-telemetry" aria-labelledby="servo-heading">
  <div class="servo-list-heading">
    <div>
      <p class="eyebrow">Bus telemetry</p>
      <h3 id="servo-heading">Detected servos</h3>
    </div>
    <div class="servo-list-actions">
      <span>{servos.length} detected</span>
      <button class="text-button" type="button" on:click={onRescan} disabled={connection !== "Online"}>
        Rescan bus
      </button>
    </div>
  </div>

  {#if servos.length === 0}
    <p class="servo-empty">No servos detected. Rescan the bus after connecting or powering a servo.</p>
  {:else}
    <div class="servo-grid">
      {#each servos as servo (servo.id)}
        <article class="servo-card">
          <div class="servo-card-heading">
            <div>
              <h4>Servo {servo.id}</h4>
              <p>{servo.model_valid ? `Model ${servo.model_h}.${servo.model_l}` : "Model unavailable"}</p>
            </div>
            <span class:telemetry-online={servo.telemetry_valid} class="telemetry-indicator">
              {servo.telemetry_valid ? "Live" : "No telemetry"}
            </span>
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
      {/each}
    </div>
  {/if}
</section>

<section class="readings" aria-label="Device readings">
  <article class="reading">
    <p class="reading-label"><span class="index">01</span> Bus utilization</p>
    <p class="reading-value">{formatBusUtilization(busUtilizationPercent)}</p>
    <p class="reading-note">All servo-bus traffic</p>
  </article>
  <article class="reading">
    <p class="reading-label"><span class="index">02</span> Bus RX</p>
    <p class="reading-value">{formatByteRate(busRxBytesPerSecond)}</p>
    <p class="reading-note">Received per second</p>
  </article>
  <article class="reading">
    <p class="reading-label"><span class="index">03</span> Bus TX</p>
    <p class="reading-value">{formatByteRate(busTxBytesPerSecond)}</p>
    <p class="reading-note">Transmitted per second</p>
  </article>
  <article class="reading">
    <p class="reading-label"><span class="index">04</span> Uptime</p>
    <p class="reading-value">{formatUptime(uptimeMs)}</p>
    <p class="reading-note">Since last boot</p>
  </article>
  <article class="reading">
    <p class="reading-label"><span class="index">05</span> Round trip</p>
    <p class="reading-value">{responseMs === null ? "--" : `${responseMs} ms`}</p>
    <p class="reading-note">Last status response</p>
  </article>
</section>
