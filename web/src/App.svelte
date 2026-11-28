<script lang="ts">
  import { onMount } from "svelte";

  type ConnectionState = "Connecting" | "Online" | "Offline" | "Invalid response";
  type StatusMessage = {
    type: "status";
    uptime_ms: number;
    free_heap_bytes: number;
  };

  let connection: ConnectionState = "Connecting";
  let uptimeMs: number | null = null;
  let freeHeapBytes: number | null = null;
  let responseMs: number | null = null;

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

  function formatHeap(bytes: number | null): string {
    return bytes === null ? "--" : `${(bytes / 1024).toFixed(1)} KB`;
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
      socket?.close();
    };
  });
</script>

<svelte:head>
  <meta name="description" content="Live status for the FTServo Tester device." />
</svelte:head>

<main class="shell">
  <header class="topbar">
    <div class="brand">
      <div class="brand-mark" aria-hidden="true">FT</div>
      <div>
        <p class="eyebrow">Bench instrument / 01</p>
        <h1>Smart Bus Servo <span>Tester</span></h1>
      </div>
    </div>
    <div class="connection" class:online={connection === "Online"} aria-live="polite">
      <span class="connection-dot"></span>
      {connection}
    </div>
  </header>

  <section class="intro" aria-labelledby="page-heading">
    <div class="intro-copy">
      <p class="eyebrow">Device link</p>
      <h2 id="page-heading">Instrument<br />status</h2>
      <p class="summary">A live view of the controller, delivered over its local WebSocket link.</p>
    </div>
    <div class="signal-art" aria-hidden="true">
      <div class="signal-ring ring-one"></div>
      <div class="signal-ring ring-two"></div>
      <div class="signal-ring ring-three"></div>
      <div class="signal-core"><span></span></div>
      <div class="signal-label">WS <i>·</i> 01</div>
    </div>
  </section>

  <section class="readings" aria-label="Device readings">
    <article class="reading">
      <p class="reading-label"><span class="index">01</span> Uptime</p>
      <p class="reading-value">{formatUptime(uptimeMs)}</p>
      <p class="reading-note">Since last boot</p>
    </article>
    <article class="reading">
      <p class="reading-label"><span class="index">02</span> Free heap</p>
      <p class="reading-value">{formatHeap(freeHeapBytes)}</p>
      <p class="reading-note">Available memory</p>
    </article>
    <article class="reading">
      <p class="reading-label"><span class="index">03</span> Round trip</p>
      <p class="reading-value">{responseMs === null ? "--" : `${responseMs} ms`}</p>
      <p class="reading-note">Last status response</p>
    </article>
  </section>

  <footer class="footer">
    <span>FTSERVO TESTER</span>
    <span>LOCAL CONTROL LINK <b></b></span>
  </footer>
</main>