<script lang="ts">
  import { onMount } from "svelte";
  import type { DeviceSettings, NetworkDraft } from "../lib/device-types";

  export let restartPending: boolean;
  export let restartMessage: string;
  export let onRestart: () => void;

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
  let settingsLoading = true;
  let networkSaving = false;
  let displaySaving = false;
  let settingsError = "";
  let networkMessage = "";
  let displayMessage = "";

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
      idleTimeoutInput = String(loaded.idle_timeout_seconds);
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
    try {
      const response = await fetch("/api/settings/display", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ idle_timeout_seconds: Number(idleTimeoutInput) })
      });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to save display settings.");
      if (settings) {
        settings.idle_timeout_seconds = Number(idleTimeoutInput);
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
      idleTimeoutInput = String(settings.idle_timeout_default_seconds);
      settings.idle_timeout_seconds = settings.idle_timeout_default_seconds;
      settings.idle_timeout_saved = false;
      displayMessage = "Configured default restored.";
    } catch (error) {
      displayMessage = error instanceof Error ? error.message : "Unable to restore the configured default.";
    } finally {
      displaySaving = false;
    }
  }

  onMount(() => {
    void loadSettings();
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
            {networkSaving ? "Saving..." : "Save network settings"}
          </button>
          {#if networkMessage}<p class="form-message" role="status">{networkMessage}</p>{/if}
        </div>
      </form>
    </section>

    <section class="settings-section display-section" aria-labelledby="display-heading">
      <div class="section-heading">
        <p class="eyebrow">02 / Screen behavior</p>
        <h3 id="display-heading">Display</h3>
      </div>
      <form class="settings-form" onsubmit={saveDisplay}>
        <label class="field timeout-field">
          <span>Idle timeout</span>
          <span class="number-input-wrap">
            <input bind:value={idleTimeoutInput} type="number" min="0" max="86400" step="1" required />
            <span>seconds</span>
          </span>
        </label>
        <p class="field-caption">Configured default: {settings.idle_timeout_default_seconds} seconds</p>
        <div class="form-actions display-actions">
          <button class="primary-button" type="submit" disabled={displaySaving}>
            {displaySaving ? "Saving..." : "Save timeout"}
          </button>
          <button class="text-button" type="button" onclick={() => void resetDisplay()}
            disabled={displaySaving || !settings.idle_timeout_saved}>
            Restore default
          </button>
          {#if displayMessage}<p class="form-message" role="status">{displayMessage}</p>{/if}
        </div>
      </form>
    </section>
  </div>
  <section class="system-section" aria-labelledby="system-heading">
    <div class="section-heading system-heading">
      <p class="eyebrow">03 / Device control</p>
      <h3 id="system-heading">System</h3>
    </div>
    <div class="system-actions">
      <button class="restart-button" type="button" onclick={onRestart} disabled={restartPending}>
        {restartPending ? "Restarting..." : "Restart device"}
      </button>
      {#if restartMessage}<p class="system-message" role="status">{restartMessage}</p>{/if}
    </div>
  </section>
{/if}
