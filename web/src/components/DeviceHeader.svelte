<script lang="ts">
  import servoLogo from "../../sts3215-favicon.svg";
  import type { BusMode, ConnectionState, DeviceView } from "../lib/device-types";

  export let activeView: DeviceView;
  export let connection: ConnectionState;
  export let busMode: BusMode = "normal";
  export let busModeKnown = false;

  const MODE_LABELS: Record<BusMode, string> = {
    normal: "Normal",
    passthrough: "Passthrough",
    snoop: "Snoop"
  };

  // Offline, the last reported mode may be stale (e.g. changed by a restart).
  $: modeConfirmed = busModeKnown && connection === "Online";
  $: modeTitle = !busModeKnown
    ? "Bus mode not yet reported by the device"
    : modeConfirmed
      ? `Servo bus mode: ${MODE_LABELS[busMode]}`
      : `Last known bus mode; the device is ${connection.toLowerCase()}`;
  export let onViewChange: (view: DeviceView) => void;
</script>

<header class="topbar">
  <div class="brand">
    <img class="brand-mark" src={servoLogo} alt="" aria-hidden="true" />
    <div>
      <p class="eyebrow">Feetech STS / SCS bus servos</p>
      <h1>Bus Servo <span>Configurator</span></h1>
    </div>
  </div>
  <nav class="view-tabs" aria-label="Device views">
    <button class:active={activeView === "status"} aria-pressed={activeView === "status"}
      onclick={() => onViewChange("status")}>Status</button>
    <button class:active={activeView === "servos"} aria-pressed={activeView === "servos"}
      disabled={busMode !== "normal"} title={busMode !== "normal" ? "Unavailable outside normal mode" : undefined}
      onclick={() => onViewChange("servos")}>Servos</button>
    <button class:active={activeView === "log"} aria-pressed={activeView === "log"}
      disabled={busMode === "normal"}
      title={busMode === "normal" ? "Packets are logged in passthrough and snoop mode" : undefined}
      onclick={() => onViewChange("log")}>Log</button>
    <button class:active={activeView === "mode"} class:mode-passthrough={busMode === "passthrough"}
      class:mode-snoop={busMode === "snoop"} aria-pressed={activeView === "mode"}
      onclick={() => onViewChange("mode")}>Mode</button>
    <button class:active={activeView === "settings"} aria-pressed={activeView === "settings"}
      onclick={() => onViewChange("settings")}>Settings</button>
  </nav>
  <button class={`mode-indicator mode-${busMode}`} class:unconfirmed={!modeConfirmed}
    type="button" title={modeTitle} aria-live="polite" onclick={() => onViewChange("mode")}>
    <span class="mode-dot"></span>
    {busModeKnown ? MODE_LABELS[busMode] : "Mode —"}
  </button>
</header>
