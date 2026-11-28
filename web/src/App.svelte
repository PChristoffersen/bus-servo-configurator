<script lang="ts">
  import { onMount } from "svelte";
  import DeviceHeader from "./components/DeviceHeader.svelte";
  import SettingsView from "./components/SettingsView.svelte";
  import StatusView from "./components/StatusView.svelte";
  import type { ConnectionState, DeviceView, StatusMessage } from "./lib/device-types";

  function viewFromPath(pathname: string): DeviceView {
    return pathname === "/settings" ? "settings" : "status";
  }

  let activeView: DeviceView = typeof window === "undefined"
    ? "status"
    : viewFromPath(window.location.pathname);
  let settingsMounted = activeView === "settings";
  let connection: ConnectionState = "Connecting";
  let uptimeMs: number | null = null;
  let freeHeapBytes: number | null = null;
  let responseMs: number | null = null;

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
      typeof message.free_heap_bytes === "number";
  }

  onMount(() => {
    let socket: WebSocket | undefined;
    let pollTimer: number | undefined;
    let reconnectTimer: number | undefined;
    let requestStartedAt = 0;
    let active = true;

    syncViewFromPath();
    window.addEventListener("popstate", syncViewFromPath);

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
      window.removeEventListener("popstate", syncViewFromPath);
      window.clearInterval(pollTimer);
      window.clearTimeout(reconnectTimer);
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
      <SettingsView {connection} />
    </div>
  {/if}

  <footer class="footer">
    <span>BUS SERVO CONFIGURATOR</span>
    <span>LOCAL CONTROL LINK <b></b></span>
  </footer>
</main>
