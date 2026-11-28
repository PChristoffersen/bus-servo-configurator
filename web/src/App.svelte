<script lang="ts">
  import { onMount } from "svelte";
  import DeviceHeader from "./components/DeviceHeader.svelte";
  import SettingsView from "./components/SettingsView.svelte";
  import StatusView from "./components/StatusView.svelte";
  import type { ConnectionState, DeviceView, StatusMessage } from "./lib/device-types";

  let activeView: DeviceView = "status";
  let settingsMounted = false;
  let connection: ConnectionState = "Connecting";
  let uptimeMs: number | null = null;
  let freeHeapBytes: number | null = null;
  let responseMs: number | null = null;
  let restartPending = false;
  let restartMessage = "";
  let restartMessageTimer: number | undefined;

  function openView(view: DeviceView) {
    activeView = view;
    if (view === "settings") settingsMounted = true;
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
    setRestartMessage("");
    try {
      const response = await fetch("/api/system/restart", { method: "POST" });
      const result = await response.json() as { error?: string };
      if (!response.ok) throw new Error(result.error || "Unable to restart the device.");
      setRestartMessage("Restart requested. Waiting for the device to reconnect.");
    } catch (error) {
      restartPending = false;
      setRestartMessage(error instanceof Error ? error.message : "Unable to restart the device.");
    }
  }

  function isStatusMessage(value: unknown): value is StatusMessage {
    if (typeof value !== "object" || value === null) return false;
    const message = value as Record<string, unknown>;
    return message.type === "status" &&
      typeof message.uptime_ms === "number" &&
      typeof message.free_heap_bytes === "number";
  }

  onMount(() => {
    let socket: WebSocket | undefined;
    let pollTimer: number | undefined;
    let reconnectTimer: number | undefined;
    let requestStartedAt = 0;
    let active = true;

    function requestStatus() {
      if (socket?.readyState !== WebSocket.OPEN) return;
      requestStartedAt = performance.now();
      socket.send("status");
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
        if (restartPending) {
          restartPending = false;
          setRestartMessage("Device restarted.", 5000);
        }
        requestStatus();
        pollTimer = window.setInterval(requestStatus, 2000);
      });

      currentSocket.addEventListener("message", (event: MessageEvent) => {
        try {
          if (typeof event.data !== "string") {
            connection = "Invalid response";
            return;
          }
          const message: unknown = JSON.parse(event.data);
          if (!isStatusMessage(message)) return;
          uptimeMs = message.uptime_ms;
          freeHeapBytes = message.free_heap_bytes;
          responseMs = Math.round(performance.now() - requestStartedAt);
        } catch {
          connection = "Invalid response";
        }
      });

      currentSocket.addEventListener("close", () => {
        window.clearInterval(pollTimer);
        connection = "Offline";
        if (active) reconnectTimer = window.setTimeout(connect, 1500);
      });

      currentSocket.addEventListener("error", () => currentSocket.close());
    }

    connect();
    return () => {
      active = false;
      window.clearInterval(pollTimer);
      window.clearTimeout(reconnectTimer);
      window.clearTimeout(restartMessageTimer);
      socket?.close();
    };
  });
</script>

<svelte:head>
  <meta name="description" content="Live status and settings for the Bus Servo Configurator." />
</svelte:head>

<main class="shell">
  <DeviceHeader {activeView} {connection} onViewChange={openView} />

  {#if activeView === "status"}
    <StatusView {uptimeMs} {freeHeapBytes} {responseMs} />
  {/if}

  {#if settingsMounted}
    <div hidden={activeView !== "settings"}>
      <SettingsView {restartPending} {restartMessage} onRestart={restartDevice} />
    </div>
  {/if}

  <footer class="footer">
    <span>BUS SERVO CONFIGURATOR</span>
    <span>LOCAL CONTROL LINK <b></b></span>
  </footer>
</main>
