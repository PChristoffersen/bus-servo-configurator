<script lang="ts">
  import ServoCard from "./ServoCard.svelte";
  import type { BusMode, ConnectionState, ServoTelemetry } from "../lib/device-types";

  export let uptimeMs: number | null;
  export let busRxBytesPerSecond: number | null;
  export let busTxBytesPerSecond: number | null;
  export let busUtilizationPercent: number | null;
  export let responseMs: number | null;
  export let servos: ServoTelemetry[];
  export let connection: ConnectionState;
  export let busMode: BusMode = "normal";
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
      <button class="text-button" type="button" on:click={onRescan} disabled={connection !== "Online" || busMode !== "normal"}>
        Rescan bus
      </button>
    </div>
  </div>

  {#if busMode !== "normal"}
    <p class="servo-empty mode-note">
      {busMode === "snoop" ? "Snoop mode: listening to another controller on the bus." : "Servo passthrough is active."}
      Values are read from that controller's own queries and are only as fresh as its polling;
      values not refreshed for 10 seconds are dimmed.
    </p>
  {/if}
  {#if servos.length === 0}
    <p class="servo-empty">
      {busMode !== "normal"
        ? "No servos seen yet. Servos appear when they answer the other controller."
        : "No servos detected. Rescan the bus after connecting or powering a servo."}
    </p>
  {:else}
    <div class="servo-grid">
      {#each servos as servo (servo.id)}
        <ServoCard {servo} showPositionGraphic={true} />
      {/each}
    </div>
  {/if}
</section>

<section class="readings" aria-label="Device readings">
  <article class="reading">
    <p class="reading-label"><span class="index">01</span> Bus utilization</p>
    <p class="reading-value">{formatBusUtilization(busUtilizationPercent)}</p>
    <p class="reading-note">{busMode === "passthrough" ? "Forwarded passthrough traffic" : busMode === "snoop" ? "Observed bus traffic" : "All servo-bus traffic"}</p>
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
