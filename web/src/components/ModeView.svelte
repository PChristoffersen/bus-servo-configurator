<script lang="ts">
  import { onMount } from "svelte";
  import type { BusMode, ConnectionState } from "../lib/device-types";

  export let connection: ConnectionState;
  export let busMode: BusMode;
  /* False until the device has reported its mode; busMode is only a placeholder then. */
  export let busModeKnown: boolean;
  export let busRxBytesPerSecond: number | null;
  export let busTxBytesPerSecond: number | null;
  export let busUtilizationPercent: number | null;
  export let onChanged: (mode: BusMode) => void;

  const MODES: { mode: BusMode; title: string }[] = [
    { mode: "normal", title: "Normal" },
    { mode: "passthrough", title: "Passthrough" },
    { mode: "snoop", title: "Snoop" }
  ];

  let selectedMode: BusMode = busMode;
  let lastBusMode: BusMode = busMode;
  let pending = false;
  let message = "";
  let errorMessage = "";
  let servoBaudRate: number | null = null;
  let consoleBaudRate: number | null = null;

  // Follow changes made elsewhere (button, other browser) unless a change is in flight.
  $: if (busMode !== lastBusMode) {
    lastBusMode = busMode;
    if (!pending) selectedMode = busMode;
  }

  function formatBaud(rate: number | null): string {
    return rate === null ? "the servo bus baud rate" : `${rate.toLocaleString()} baud`;
  }

  function formatByteRate(bytesPerSecond: number | null): string {
    if (bytesPerSecond === null) return "--";
    return bytesPerSecond >= 1024
      ? `${(bytesPerSecond / 1024).toFixed(1)} KB/s`
      : `${Math.round(bytesPerSecond)} B/s`;
  }

  async function loadBaudRates() {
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

  async function applyMode() {
    pending = true;
    message = "";
    errorMessage = "";
    try {
      const response = await fetch("/api/system/mode", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ mode: selectedMode })
      });
      const result = await response.json().catch(() => ({}));
      if (!response.ok) throw new Error(result.error || "Unable to change the bus mode.");
      const mode: BusMode = result.mode;
      onChanged(mode);
      message = mode === "passthrough"
        ? "Passthrough started. Connect your PC tool to the console serial port."
        : mode === "snoop"
          ? "Snoop mode started. The controller only listens to the bus."
          : "Normal mode restored. The servo bus is being rescanned.";
    } catch (error) {
      errorMessage = error instanceof Error ? error.message : "Unable to change the bus mode.";
    } finally {
      pending = false;
    }
  }

  onMount(() => {
    void loadBaudRates();
  });
</script>

<section class="settings-heading" aria-labelledby="mode-heading">
  <div>
    <p class="eyebrow">Servo bus</p>
    <h2 id="mode-heading">Mode</h2>
  </div>
</section>

<section class="mode-panel" aria-label="Bus mode">
  <fieldset class="mode-options">
    <legend class="eyebrow">Select how the controller uses the servo bus</legend>
    <div class="mode-option-list">
      {#each MODES as option (option.mode)}
      <label class={`mode-option ${option.mode}`}>
        <input type="radio" name="bus-mode" value={option.mode} bind:group={selectedMode}
          disabled={pending || !busModeKnown} />
        <strong>
          {option.title}
          {#if busModeKnown && busMode === option.mode}<span class="mode-current">Active</span>{/if}
        </strong>
        <span>
          {#if option.mode === "normal"}
            The controller scans and polls the servos, and the Servos page can command them.
          {:else if option.mode === "passthrough"}
            A PC tool talks to the servos through the console serial port at
            {formatBaud(consoleBaudRate)}. The console command line and log output are stopped.
            {#if consoleBaudRate !== null && servoBaudRate !== null && consoleBaudRate !== servoBaudRate}
              The servo bus stays at {formatBaud(servoBaudRate)}; bytes are forwarded between the two rates.
            {/if}
          {:else}
            Another controller owns the bus. This board only listens, at the bus baud rate from
            Settings ({formatBaud(servoBaudRate)}), and never transmits; the console stays available.
          {/if}
        </span>
      </label>
    {/each}
    </div>
  </fieldset>
  <p class="field-caption mode-caption">
    Outside normal mode, servo values come from the other controller's queries.
  </p>
  <div class="form-actions">
    <button class="primary-button" type="button" onclick={() => void applyMode()}
      disabled={pending || !busModeKnown || connection !== "Online" || selectedMode === busMode}>
      {pending ? "Switching..." : "Apply mode"}
    </button>
    {#if !busModeKnown}
      <p class="form-message" role="status">Waiting for the device to report its mode…</p>
    {:else if message}<p class="form-message" role="status">{message}</p>{/if}
  </div>
  {#if errorMessage}<p class="notice error" role="alert">{errorMessage}</p>{/if}
</section>

{#if busModeKnown && busMode !== "normal"}
  <section class="readings mode-readings" aria-label="Observed traffic">
    <article class="reading">
      <p class="reading-label"><span class="index">01</span> Bus utilization</p>
      <p class="reading-value">{busUtilizationPercent === null ? "--" : `${busUtilizationPercent.toFixed(1)}%`}</p>
      <p class="reading-note">{busMode === "snoop" ? "Observed traffic" : "Forwarded traffic"}</p>
    </article>
    <article class="reading">
      <p class="reading-label"><span class="index">02</span> {busMode === "snoop" ? "Bus RX" : "Servo to PC"}</p>
      <p class="reading-value">{formatByteRate(busRxBytesPerSecond)}</p>
      <p class="reading-note">{busMode === "snoop" ? "All bytes seen on the bus" : "Received from the bus"}</p>
    </article>
    <article class="reading">
      <p class="reading-label"><span class="index">03</span> {busMode === "snoop" ? "Bus TX" : "PC to servo"}</p>
      <p class="reading-value">{formatByteRate(busTxBytesPerSecond)}</p>
      <p class="reading-note">{busMode === "snoop" ? "Always zero in snoop mode" : "Transmitted to the bus"}</p>
    </article>
  </section>
{/if}
