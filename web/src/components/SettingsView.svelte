<script lang="ts">
  import { onMount } from "svelte";
  import FirmwareUpdate from "./FirmwareUpdate.svelte";
  import type { BusMode, ConnectionState, DeviceSettings, NetworkDraft } from "../lib/device-types";

  export let connection: ConnectionState;
  export let busMode: BusMode = "normal";
  $: baudLocked = busMode === "passthrough";

  let settings: DeviceSettings | null = null;
  let networkDraft: NetworkDraft = {
    wifi_mode: "ap",
    sta_ssid: "",
    ap_ssid: "",
    ap_subnet: "",
    mdns_hostname: "",
    sta_password: "",
    ap_password: ""
  };
  let idleTimeoutInput = "";
  let idleTimeoutDisabled = false;
  let servoBaudRateInput = "";
  let telemetryIdleIntervalInput = "";
  let telemetryMovingIntervalInput = "";
  let settingsLoading = true;
  let networkSaving = false;
  let displaySaving = false;
  let servoSaving = false;
  let telemetrySaving = false;
  let settingsError = "";
  let networkMessage = "";
  let displayMessage = "";
  let servoMessage = "";
  let telemetryMessage = "";
  let restartPending = false;
  let restartMessage = "";
  let restartMessageTimer: number | undefined;
  let disconnectedAfterRestart = false;

  $: if (restartPending && connection !== "Online") disconnectedAfterRestart = true;
  $: if (restartPending && disconnectedAfterRestart && connection === "Online") {
    restartPending = false;
    disconnectedAfterRestart = false;
    setRestartMessage("Device restarted.", 5000);
  }

  function setRestartMessage(message: string, clearAfterMs?: number) {
    window.clearTimeout(restartMessageTimer);
    restartMessageTimer = undefined;
    restartMessage = message;
    if (clearAfterMs !== undefined) {
      restartMessageTimer = window.setTimeout(() => {
        restartMessage = "";
        restartMessageTimer = undefined;
      }, clearAfterMs);
    }
  }

  async function restartDevice() {
    if (!window.confirm("Restart the device now?")) return;
    restartPending = true;
    disconnectedAfterRestart = false;
    setRestartMessage("");
    try {
      const response = await fetch("/api/system/restart", { method: "POST" });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to restart the device.");
      setRestartMessage("Restart requested. Waiting for the device to reconnect.");
    } catch (error) {
      restartPending = false;
      disconnectedAfterRestart = false;
      setRestartMessage(error instanceof Error ? error.message : "Unable to restart the device.");
    }
  }

  async function loadSettings() {
    settingsLoading = true;
    settingsError = "";
    try {
      const response = await fetch("/api/settings", { cache: "no-store" });
      if (!response.ok) throw new Error("Unable to load device settings.");
      const loaded = await response.json() as DeviceSettings;
      settings = loaded;
      networkDraft = {
        wifi_mode: loaded.wifi_mode,
        sta_ssid: loaded.sta_ssid,
        ap_ssid: loaded.ap_ssid,
        ap_subnet: loaded.ap_subnet,
        mdns_hostname: loaded.mdns_hostname,
        sta_password: "",
        ap_password: ""
      };
      idleTimeoutDisabled = loaded.idle_timeout_seconds === 0;
      idleTimeoutInput = String(loaded.idle_timeout_seconds || loaded.idle_timeout_default_seconds || "");
      servoBaudRateInput = String(loaded.servo_baud_rate);
      telemetryIdleIntervalInput = String(loaded.servo_telemetry_idle_interval_ms);
      telemetryMovingIntervalInput = String(loaded.servo_telemetry_moving_interval_ms);
    } catch (error) {
      settingsError = error instanceof Error ? error.message : "Unable to load device settings.";
    } finally {
      settingsLoading = false;
    }
  }

  async function saveNetwork(event: SubmitEvent) {
    event.preventDefault();
    networkSaving = true;
    networkMessage = "";
    try {
      const response = await fetch("/api/settings/network", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({
          wifi_mode: networkDraft.wifi_mode,
          sta_ssid: networkDraft.sta_ssid,
          ap_ssid: networkDraft.ap_ssid,
          ap_subnet: networkDraft.ap_subnet,
          mdns_hostname: networkDraft.mdns_hostname,
          sta_password: networkDraft.sta_password || (settings?.sta_password_configured ? null : ""),
          ap_password: networkDraft.ap_password || null
        })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to save network settings.");
      networkDraft.sta_password = "";
      networkDraft.ap_password = "";
      networkMessage = "Network settings saved. Restart the device to apply them.";
      await loadSettings();
    } catch (error) {
      networkMessage = error instanceof Error ? error.message : "Unable to save network settings.";
    } finally {
      networkSaving = false;
    }
  }

  async function saveDisplay(event: SubmitEvent) {
    event.preventDefault();
    displaySaving = true;
    displayMessage = "";
    const timeoutSeconds = idleTimeoutDisabled ? 0 : Number(idleTimeoutInput);
    try {
      const response = await fetch("/api/settings/display", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ idle_timeout_seconds: timeoutSeconds })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to save display settings.");
      if (settings) {
        settings.idle_timeout_seconds = timeoutSeconds;
        settings.idle_timeout_saved = true;
      }
      displayMessage = "Display settings saved.";
    } catch (error) {
      displayMessage = error instanceof Error ? error.message : "Unable to save display settings.";
    } finally {
      displaySaving = false;
    }
  }

  async function resetDisplay() {
    if (!settings) return;
    displaySaving = true;
    displayMessage = "";
    try {
      const response = await fetch("/api/settings/display", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ use_default: true })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to restore the configured default.");
      idleTimeoutDisabled = settings.idle_timeout_default_seconds === 0;
      idleTimeoutInput = String(settings.idle_timeout_default_seconds || "");
      settings.idle_timeout_seconds = settings.idle_timeout_default_seconds;
      settings.idle_timeout_saved = false;
      displayMessage = "Configured default restored.";
    } catch (error) {
      displayMessage = error instanceof Error ? error.message : "Unable to restore the configured default.";
    } finally {
      displaySaving = false;
    }
  }

  async function saveServo(event: SubmitEvent) {
    event.preventDefault();
    servoSaving = true;
    servoMessage = "";
    const baudRate = Number(servoBaudRateInput);
    try {
      const response = await fetch("/api/settings/servo", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ servo_baud_rate: baudRate })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to save the servo baud rate.");
      if (settings) {
        settings.servo_baud_rate = baudRate;
        settings.servo_baud_rate_saved = true;
      }
      servoMessage = "Servo bus baud rate saved and applied immediately.";
    } catch (error) {
      servoMessage = error instanceof Error ? error.message : "Unable to save the servo baud rate.";
    } finally {
      servoSaving = false;
    }
  }

  async function resetServo() {
    if (!settings) return;
    servoSaving = true;
    servoMessage = "";
    try {
      const response = await fetch("/api/settings/servo", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ use_default: true })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to restore the configured baud rate.");
      servoBaudRateInput = String(settings.servo_baud_rate_default);
      settings.servo_baud_rate = settings.servo_baud_rate_default;
      settings.servo_baud_rate_saved = false;
      servoMessage = "Configured default restored and applied.";
    } catch (error) {
      servoMessage = error instanceof Error ? error.message : "Unable to restore the configured baud rate.";
    } finally {
      servoSaving = false;
    }
  }

  async function saveTelemetry(event: SubmitEvent) {
    event.preventDefault();
    telemetrySaving = true;
    telemetryMessage = "";
    const idleInterval = Number(telemetryIdleIntervalInput);
    const movingInterval = Number(telemetryMovingIntervalInput);
    try {
      const response = await fetch("/api/settings/servo", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({
          servo_telemetry_idle_interval_ms: idleInterval,
          servo_telemetry_moving_interval_ms: movingInterval
        })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to save telemetry intervals.");
      if (settings) {
        settings.servo_telemetry_idle_interval_ms = idleInterval;
        settings.servo_telemetry_moving_interval_ms = movingInterval;
        settings.servo_telemetry_intervals_saved = true;
      }
      telemetryMessage = "Telemetry intervals saved and applied.";
    } catch (error) {
      telemetryMessage = error instanceof Error ? error.message : "Unable to save telemetry intervals.";
    } finally {
      telemetrySaving = false;
    }
  }

  async function resetTelemetry() {
    if (!settings) return;
    telemetrySaving = true;
    telemetryMessage = "";
    try {
      const response = await fetch("/api/settings/servo", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ use_telemetry_defaults: true })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to restore telemetry defaults.");
      telemetryIdleIntervalInput = String(settings.servo_telemetry_idle_interval_default_ms);
      telemetryMovingIntervalInput = String(settings.servo_telemetry_moving_interval_default_ms);
      settings.servo_telemetry_idle_interval_ms = settings.servo_telemetry_idle_interval_default_ms;
      settings.servo_telemetry_moving_interval_ms = settings.servo_telemetry_moving_interval_default_ms;
      settings.servo_telemetry_intervals_saved = false;
      telemetryMessage = "Configured telemetry defaults restored.";
    } catch (error) {
      telemetryMessage = error instanceof Error ? error.message : "Unable to restore telemetry defaults.";
    } finally {
      telemetrySaving = false;
    }
  }

  onMount(() => {
    void loadSettings();
    return () => window.clearTimeout(restartMessageTimer);
  });
</script>

<section class="settings-heading" aria-labelledby="settings-heading">
  <div>
    <p class="eyebrow">Configuration / 02</p>
    <h2 id="settings-heading">Device settings</h2>
  </div>
  <button class="text-button reload-button" onclick={() => void loadSettings()} disabled={settingsLoading}>
    {settingsLoading ? "Loading..." : "Reload settings"}
  </button>
</section>

{#if settingsError}
  <p class="notice error" role="alert">{settingsError}</p>
{:else if settingsLoading && !settings}
  <p class="settings-loading" aria-live="polite">Reading device configuration...</p>
{:else if settings}
  <div class="settings-layout">
    <section class="settings-section" aria-labelledby="network-heading">
      <div class="section-heading">
        <p class="eyebrow">01 / Connectivity</p>
        <h3 id="network-heading">Network</h3>
      </div>
      <form class="settings-form" onsubmit={saveNetwork}>
        <fieldset class="mode-field">
          <legend>Wi-Fi mode</legend>
          <div class="mode-tabs">
            <button type="button" class:active={networkDraft.wifi_mode === "ap"}
              aria-pressed={networkDraft.wifi_mode === "ap"} onclick={() => networkDraft.wifi_mode = "ap"}>
              Access point
            </button>
            <button type="button" class:active={networkDraft.wifi_mode === "sta"}
              aria-pressed={networkDraft.wifi_mode === "sta"} onclick={() => networkDraft.wifi_mode = "sta"}>
              Join a network
            </button>
          </div>
        </fieldset>

        {#if networkDraft.wifi_mode === "ap"}
          <label class="field">
            <span>Access point name</span>
            <input bind:value={networkDraft.ap_ssid} maxlength="32" autocomplete="off" required />
          </label>
          <label class="field">
            <span>New access point password</span>
            <input bind:value={networkDraft.ap_password} type="password" minlength="8" maxlength="63"
              autocomplete="new-password" placeholder={settings.ap_password_configured ? "Saved password unchanged" : "Set a password"} />
          </label>
          <label class="field">
            <span>Access point subnet</span>
            <input bind:value={networkDraft.ap_subnet} maxlength="19" placeholder="Default subnet" />
          </label>
        {:else}
          <label class="field">
            <span>Network name</span>
            <input bind:value={networkDraft.sta_ssid} maxlength="32" autocomplete="off" required />
          </label>
          <label class="field">
            <span>New network password</span>
            <input bind:value={networkDraft.sta_password} type="password" maxlength="63"
              autocomplete="new-password" placeholder={settings.sta_password_configured ? "Saved password unchanged" : "Set a password"} />
          </label>
        {/if}

        <label class="field">
          <span>mDNS hostname</span>
          <input bind:value={networkDraft.mdns_hostname} maxlength="63" autocomplete="off" />
        </label>
        <div class="form-actions">
          <button class="primary-button" type="submit" disabled={networkSaving || settingsLoading}>
            Save
          </button>
          {#if networkMessage}<p class="form-message" role="status">{networkMessage}</p>{/if}
        </div>
      </form>
    </section>

    <div class="settings-side-column">
      <section class="settings-section display-section" aria-labelledby="display-heading">
        <div class="section-heading">
          <p class="eyebrow">02 / Screen behavior</p>
          <h3 id="display-heading">Display</h3>
        </div>
        <form class="settings-form" onsubmit={saveDisplay}>
          <label class="field timeout-field">
            <span>Idle timeout</span>
            <span class="number-input-wrap">
              <input bind:value={idleTimeoutInput} type="number" min="1" max="86400" step="1" required
                disabled={idleTimeoutDisabled} />
              <span>seconds</span>
            </span>
          </label>
          <label class="timeout-toggle">
            <input bind:checked={idleTimeoutDisabled} type="checkbox" />
            <span>Disable idle timeout</span>
          </label>
          <p class="field-caption">Configured default: {settings.idle_timeout_default_seconds} seconds</p>
          <div class="form-actions display-actions">
            <button class="primary-button" type="submit" disabled={displaySaving}>
              Save
            </button>
            <button class="text-button" type="button" onclick={() => void resetDisplay()}
              disabled={displaySaving || !settings.idle_timeout_saved}>
              Restore default
            </button>
            {#if displayMessage}<p class="form-message" role="status">{displayMessage}</p>{/if}
          </div>
        </form>
      </section>
      <section class="settings-section servo-section" aria-labelledby="servo-heading">
        <div class="section-heading">
          <p class="eyebrow">03 / Servo bus</p>
          <h3 id="servo-heading">Communication</h3>
        </div>
        <form class="settings-form" onsubmit={saveServo}>
          <label class="field servo-baud-field">
            <span>Bus baud rate</span>
            <select bind:value={servoBaudRateInput} required disabled={baudLocked}>
              {#each settings.servo_baud_rates as baudRate}
                <option value={String(baudRate)}>{baudRate.toLocaleString()} baud</option>
              {/each}
            </select>
          </label>
          <p class="field-caption">
            {#if baudLocked}
              The baud rate cannot be changed while servo passthrough is active.
            {:else if busMode === "snoop"}
              Snoop mode listens at this rate; it must match the controller that owns the bus.
            {:else}
              Must match the servos' configured rate. Default: {settings.servo_baud_rate_default.toLocaleString()} baud.
            {/if}
          </p>
          <div class="form-actions">
            <button class="primary-button" type="submit" disabled={servoSaving || settingsLoading || baudLocked}>
              Save
            </button>
            <button class="text-button" type="button" onclick={() => void resetServo()}
              disabled={servoSaving || !settings.servo_baud_rate_saved || baudLocked}>
              Restore default
            </button>
            {#if servoMessage}<p class="form-message" role="status">{servoMessage}</p>{/if}
          </div>
        </form>
        <form class="settings-form telemetry-settings-form" onsubmit={saveTelemetry}>
          <p class="eyebrow">Telemetry polling</p>
          <label class="field timeout-field">
            <span>Idle interval</span>
            <span class="number-input-wrap">
              <input bind:value={telemetryIdleIntervalInput} type="number" min="20" max="60000" step="1" required />
              <span>ms</span>
            </span>
          </label>
          <label class="field timeout-field">
            <span>Moving interval</span>
            <span class="number-input-wrap">
              <input bind:value={telemetryMovingIntervalInput} type="number" min="20" max="60000" step="1" required />
              <span>ms</span>
            </span>
          </label>
          <p class="field-caption">
            Uses the moving interval while a servo is moving or telemetry is invalid. Moving interval must not exceed idle interval.
            Defaults: {settings.servo_telemetry_idle_interval_default_ms} ms idle /
            {settings.servo_telemetry_moving_interval_default_ms} ms moving.
          </p>
          <div class="form-actions">
            <button class="primary-button" type="submit" disabled={telemetrySaving || settingsLoading}>
              Save
            </button>
            <button class="text-button" type="button" onclick={() => void resetTelemetry()}
              disabled={telemetrySaving || !settings.servo_telemetry_intervals_saved}>
              Restore defaults
            </button>
            {#if telemetryMessage}<p class="form-message" role="status">{telemetryMessage}</p>{/if}
          </div>
        </form>
      </section>
    </div>
  </div>
  <FirmwareUpdate {connection} firmware={settings} onUpdated={() => void loadSettings()} />
  <section class="system-section" aria-labelledby="system-heading">
    <div class="section-heading system-heading">
      <p class="eyebrow">05 / Device control</p>
      <h3 id="system-heading">System</h3>
    </div>
    <div class="system-actions">
      <button class="restart-button" type="button" onclick={() => void restartDevice()} disabled={restartPending}>
        {restartPending ? "Restarting..." : "Restart device"}
      </button>
      {#if restartMessage}<p class="system-message" role="status">{restartMessage}</p>{/if}
    </div>
  </section>
{/if}
