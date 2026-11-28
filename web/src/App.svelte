<script lang="ts">
  import { onMount } from "svelte";
  import DeviceHeader from "./components/DeviceHeader.svelte";
  import SettingsView from "./components/SettingsView.svelte";
  import StatusView from "./components/StatusView.svelte";
  import type { ConnectionState, DeviceView, ServoTelemetry, StatusMessage } from "./lib/device-types";

  function viewFromPath(pathname: string): DeviceView {
    return pathname === "/settings" ? "settings" : "status";
  }

  let activeView: DeviceView = typeof window === "undefined"
    ? "status"
    : viewFromPath(window.location.pathname);
  let settingsMounted = activeView === "settings";
  let connection: ConnectionState = "Connecting";
  let uptimeMs: number | null = null;
  let busRxBytesPerSecond: number | null = null;
  let busTxBytesPerSecond: number | null = null;
  let busUtilizationPercent: number | null = null;
  let responseMs: number | null = null;
  let servos: ServoTelemetry[] = [];
  let socket: WebSocket | undefined;

  function isServoTelemetry(value: unknown): value is ServoTelemetry {
    if (typeof value !== "object" || value === null) return false;
    const servo = value as Record<string, unknown>;
    return typeof servo.id === "number" &&
      typeof servo.model_l === "number" &&
      typeof servo.model_h === "number" &&
      typeof servo.model_valid === "boolean" &&
      typeof servo.position === "number" &&
      typeof servo.speed === "number" &&
      typeof servo.load === "number" &&
      typeof servo.current === "number" &&
      typeof servo.voltage === "number" &&
      typeof servo.temperature === "number" &&
      typeof servo.torque_enabled === "boolean" &&
      typeof servo.moving === "boolean" &&
      typeof servo.telemetry_valid === "boolean" &&
      typeof servo.telemetry_updated_at_ms === "number";
  }

  function setView(view: DeviceView) {
    activeView = view;
    if (view === "settings") settingsMounted = true;
  }

  function openView(view: DeviceView) {
    const path = view === "settings" ? "/settings" : "/";
    if (window.location.pathname !== path) {
      window.history.pushState(null, "", path);
    }
    setView(view);
  }

  function syncViewFromPath() {
    const { pathname } = window.location;
    if (pathname !== "/" && pathname !== "/settings") {
      window.history.replaceState(null, "", "/");
    }
    setView(viewFromPath(pathname));
  }

  function isStatusMessage(value: unknown): value is StatusMessage {
    if (typeof value !== "object" || value === null) return false;
    const message = value as Record<string, unknown>;
    return message.type === "status" &&
      typeof message.uptime_ms === "number" &&
    typeof message.bus_utilization_percent === "number" &&
    typeof message.bus_rx_bytes_per_second === "number" &&
    typeof message.bus_tx_bytes_per_second === "number" &&
      Array.isArray(message.servos) &&
      message.servos.every(isServoTelemetry);
  }

  function isPongMessage(value: unknown): value is { type: "pong" } {
    return typeof value === "object" && value !== null &&
      (value as Record<string, unknown>).type === "pong";
  }

  function requestRescan() {
    if (socket?.readyState === WebSocket.OPEN) {
      socket.send("rescan");
    }
  }

  onMount(() => {
    let pingTimer: number | undefined;
    let reconnectTimer: number | undefined;
    let requestStartedAt = 0;
    let pingPending = false;
    let active = true;

    syncViewFromPath();
    window.addEventListener("popstate", syncViewFromPath);

    function requestStatus() {
      if (socket?.readyState !== WebSocket.OPEN) return;
      socket.send("status");
    }

    function sendPing() {
      if (socket?.readyState !== WebSocket.OPEN || pingPending) return;
      requestStartedAt = performance.now();
      pingPending = true;
      socket.send("ping");
    }

    function connect() {
      if (!active) return;
      connection = "Connecting";
      const address = new URL("/ws", window.location.href);
      address.protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
      const currentSocket = new WebSocket(address);
      socket = currentSocket;

      currentSocket.addEventListener("open", () => {
        connection = "Online";
        requestStatus();
        sendPing();
        pingTimer = window.setInterval(sendPing, 2000);
      });

      currentSocket.addEventListener("message", (event: MessageEvent) => {
        try {
          if (typeof event.data !== "string") {
            connection = "Invalid response";
            return;
          }
          const message: unknown = JSON.parse(event.data);
          if (isPongMessage(message)) {
            if (pingPending) {
              responseMs = Math.round(performance.now() - requestStartedAt);
              pingPending = false;
            }
            return;
          }
          if (!isStatusMessage(message)) return;
          uptimeMs = message.uptime_ms;
          busRxBytesPerSecond = message.bus_rx_bytes_per_second;
          busTxBytesPerSecond = message.bus_tx_bytes_per_second;
          busUtilizationPercent = message.bus_utilization_percent;
          servos = message.servos;
        } catch {
          connection = "Invalid response";
        }
      });

      currentSocket.addEventListener("close", () => {
        window.clearInterval(pingTimer);
        pingPending = false;
        connection = "Offline";
        if (active) reconnectTimer = window.setTimeout(connect, 1500);
      });

      currentSocket.addEventListener("error", () => currentSocket.close());
    }

    connect();
    return () => {
      active = false;
      window.removeEventListener("popstate", syncViewFromPath);
      window.clearInterval(pingTimer);
      window.clearTimeout(reconnectTimer);
      socket?.close();
      socket = undefined;
    };
  });
</script>

<svelte:head>
  <meta name="description" content="Live status and settings for the Bus Servo Configurator." />
</svelte:head>

<main class="shell">
  <DeviceHeader {activeView} {connection} onViewChange={openView} />

  {#if activeView === "status"}
    <StatusView {uptimeMs} {busRxBytesPerSecond} {busTxBytesPerSecond} {busUtilizationPercent} {responseMs} {servos} {connection} onRescan={requestRescan} />
  {/if}

  {#if settingsMounted}
    <div hidden={activeView !== "settings"}>
      <SettingsView {connection} />
    </div>
  {/if}

  <footer class="footer">
    <span>BUS SERVO CONFIGURATOR</span>
    <span>LOCAL CONTROL LINK <b></b></span>
  </footer>
</main>
