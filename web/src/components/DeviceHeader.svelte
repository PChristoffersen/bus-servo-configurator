<script lang="ts">
  import servoLogo from "../../sts3215-favicon.svg";
  import type { BusMode, ConnectionState, DeviceView } from "../lib/device-types";

  export let activeView: DeviceView;
  export let connection: ConnectionState;
  export let busMode: BusMode = "normal";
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
    <button class:active={activeView === "mode"} class:mode-passthrough={busMode === "passthrough"}
      class:mode-snoop={busMode === "snoop"} aria-pressed={activeView === "mode"}
      onclick={() => onViewChange("mode")}>Mode</button>
    <button class:active={activeView === "settings"} aria-pressed={activeView === "settings"}
      onclick={() => onViewChange("settings")}>Settings</button>
  </nav>
  <div class="connection" class:online={connection === "Online"} aria-live="polite">
    <span class="connection-dot"></span>
    {connection}
  </div>
</header>
