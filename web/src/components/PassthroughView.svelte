<script lang="ts">
  import { onMount } from "svelte";
  import type { ConnectionState } from "../lib/device-types";

  export let connection: ConnectionState;
  export let passthroughActive: boolean;
  export let busRxBytesPerSecond: number | null;
  export let busTxBytesPerSecond: number | null;
  export let busUtilizationPercent: number | null;
  export let onChanged: (active: boolean) => void;

  let pending = false;
  let message = "";
  let errorMessage = "";
  let servoBaudRate: number | null = null;
  let consoleBaudRate: number | null = null;

  async function loadBaudRate() {
    try {
      const response = await fetch("/api/settings", { cache: "no-store" });
      if (!response.ok) return;
      const settings = await response.json();
      if (typeof settings.servo_baud_rate === "number") servoBaudRate = settings.servo_baud_rate;
      if (typeof settings.passthrough_console_baud_rate === "number") {
        consoleBaudRate = settings.passthrough_console_baud_rate;
      }
    } catch {
      servoBaudRate = null;
      consoleBaudRate = null;
    }
  }

  async function setPassthrough(enabled: boolean) {
    pending = true;
    message = "";
    errorMessage = "";
    try {
      const response = await fetch("/api/system/passthrough", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ enabled })
      });
      const result = await response.json().catch(() => ({}));
      if (!response.ok) {
        throw new Error(result.error || `Unable to ${enabled ? "start" : "stop"} servo passthrough.`);
      }
      const active = result.passthrough_active === true;
      onChanged(active);
      message = active
        ? "Passthrough started. Connect your PC tool to the console serial port."
        : "Passthrough stopped. The servo bus is being rescanned.";
    } catch (error) {
      errorMessage = error instanceof Error ? error.message : "Unable to change servo passthrough.";
    } finally {
      pending = false;
    }
  }

  function formatByteRate(bytesPerSecond: number | null): string {
    if (bytesPerSecond === null) return "--";
    return bytesPerSecond >= 1024
      ? `${(bytesPerSecond / 1024).toFixed(1)} KB/s`
      : `${Math.round(bytesPerSecond)} B/s`;
  }

  onMount(() => {
    void loadBaudRate();
  });
</script>

<section class="settings-heading" aria-labelledby="passthrough-heading">
  <div>
    <p class="eyebrow">Bus mode</p>
    <h2 id="passthrough-heading">Servo passthrough</h2>
  </div>
  <div class="passthrough-state" class:active={passthroughActive} aria-live="polite">
    <span class="passthrough-dot"></span>
    {passthroughActive ? "Passthrough" : "Normal"}
  </div>
</section>

<section class="passthrough-panel" aria-label="Passthrough control">
  <p class="passthrough-description">
    Passthrough forwards raw traffic between the console serial port and the servo bus, so a PC
    tool can talk to the servos directly through this device.
  </p>
  <ul class="passthrough-steps">
    <li>The console command line is stopped and all log output is silenced.</li>
    <li>
      The console serial port is flushed and switched to the servo bus baud rate
      {#if consoleBaudRate !== null}(<strong>{consoleBaudRate.toLocaleString()} baud</strong>){/if}.
      {#if consoleBaudRate !== null && servoBaudRate !== null && consoleBaudRate !== servoBaudRate}
        The servo bus runs at {servoBaudRate.toLocaleString()} baud; the console is capped at the
        highest rate the USB serial bridge supports and bytes are forwarded between the two rates.
      {/if}
    </li>
    <li>Telemetry polling and servo controls are paused; the Servos page is unavailable.</li>
    <li>Leaving passthrough restores the console and rescans the servo bus.</li>
  </ul>
  <p class="field-caption passthrough-caption">
    A long press on the board button also toggles passthrough. The second LED is blue while it is active.
  </p>
  <div class="form-actions">
    {#if passthroughActive}
      <button class="primary-button" type="button" onclick={() => void setPassthrough(false)}
        disabled={pending || connection !== "Online"}>
        {pending ? "Stopping..." : "Stop passthrough"}
      </button>
    {:else}
      <button class="primary-button" type="button" onclick={() => void setPassthrough(true)}
        disabled={pending || connection !== "Online"}>
        {pending ? "Starting..." : "Start passthrough"}
      </button>
    {/if}
    {#if message}<p class="form-message" role="status">{message}</p>{/if}
  </div>
  {#if errorMessage}<p class="notice error" role="alert">{errorMessage}</p>{/if}
</section>

{#if passthroughActive}
  <section class="readings passthrough-readings" aria-label="Forwarded traffic">
    <article class="reading">
      <p class="reading-label"><span class="index">01</span> Bus utilization</p>
      <p class="reading-value">{busUtilizationPercent === null ? "--" : `${busUtilizationPercent.toFixed(1)}%`}</p>
      <p class="reading-note">Forwarded traffic</p>
    </article>
    <article class="reading">
      <p class="reading-label"><span class="index">02</span> Servo to PC</p>
      <p class="reading-value">{formatByteRate(busRxBytesPerSecond)}</p>
      <p class="reading-note">Received from the bus</p>
    </article>
    <article class="reading">
      <p class="reading-label"><span class="index">03</span> PC to servo</p>
      <p class="reading-value">{formatByteRate(busTxBytesPerSecond)}</p>
      <p class="reading-note">Transmitted to the bus</p>
    </article>
  </section>
{/if}
