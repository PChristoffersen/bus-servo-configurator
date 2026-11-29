<script lang="ts">
  import { onMount } from "svelte";
  import DeviceHeader from "./components/DeviceHeader.svelte";
  import ModeView from "./components/ModeView.svelte";
  import PacketLogView from "./components/PacketLogView.svelte";
  import ServoDetailView from "./components/ServoDetailView.svelte";
  import ServoSetupView from "./components/ServoSetupView.svelte";
  import ServosView from "./components/ServosView.svelte";
  import SettingsView from "./components/SettingsView.svelte";
  import StatusView from "./components/StatusView.svelte";
  import { appendLiveSamples, loadBoardHistory } from "./lib/telemetry-history";
  import { applyLogFrame, clearPacketLog, currentLogSeq } from "./lib/packet-log";
  import type {
    BusMode,
    ConnectionState,
    DeviceView,
    EepromRegistersErrorMessage,
    EepromRegistersMessage,
    RegisterValue,
    ServoTelemetry,
    StatusMessage
  } from "./lib/device-types";

  type ServoDetailViewMode = "telemetry" | "registers" | "history";
  type Route = {
    view: DeviceView;
    servoId: number | null;
    servoDetailView: ServoDetailViewMode;
    path: string;
    setup?: boolean;
  };
  type EepromReadState = {
    servoId: number;
    registers: RegisterValue[] | null;
    loading: boolean;
    error: string | null;
  };

  const RAM_REGISTER_HEX_LENGTH = (0x46 - 0x28 + 1) * 2;
  const EEPROM_REGISTER_BYTE_COUNT = 36;

  function routeFromPath(pathname: string): Route {
    if (pathname === "/settings") {
      return { view: "settings", servoId: null, servoDetailView: "telemetry", path: "/settings" };
    }
    if (pathname === "/mode") {
      return { view: "mode", servoId: null, servoDetailView: "telemetry", path: "/mode" };
    }
    if (pathname === "/log") {
      return { view: "log", servoId: null, servoDetailView: "telemetry", path: "/log" };
    }
    if (pathname === "/servos/setup" || pathname === "/servos/setup/") {
      return { view: "servos", servoId: null, servoDetailView: "telemetry", path: "/servos/setup", setup: true };
    }
    if (pathname === "/servos" || pathname === "/servos/") {
      return { view: "servos", servoId: null, servoDetailView: "telemetry", path: "/servos" };
    }

    const servoMatch = pathname.match(/^\/servos\/(\d+)(?:\/(registers|history))?\/?$/);
    if (servoMatch) {
      const servoId = Number(servoMatch[1]);
      if (Number.isInteger(servoId) && servoId >= 0 && servoId <= 253) {
        const servoDetailView: ServoDetailViewMode =
          servoMatch[2] === "registers" || servoMatch[2] === "history" ? servoMatch[2] : "telemetry";
        const detailPath = servoDetailView === "telemetry" ? "" : `/${servoDetailView}`;
        return {
          view: "servos",
          servoId,
          servoDetailView,
          path: `/servos/${servoId}${detailPath}`
        };
      }
    }
    return { view: "status", servoId: null, servoDetailView: "telemetry", path: "/" };
  }

  const initialRoute = typeof window === "undefined"
    ? { view: "status" as DeviceView, servoId: null, servoDetailView: "telemetry" as ServoDetailViewMode }
    : routeFromPath(window.location.pathname);
  let activeView: DeviceView = initialRoute.view;
  let selectedServoId: number | null = initialRoute.servoId;
  let selectedServoDetailView: ServoDetailViewMode = initialRoute.servoDetailView;
  let servoSetupOpen = "setup" in initialRoute && initialRoute.setup === true;
  let settingsMounted = activeView === "settings";
  let connection: ConnectionState = "Connecting";
  let busRxBytesPerSecond: number | null = null;
  let busTxBytesPerSecond: number | null = null;
  let busUtilizationPercent: number | null = null;
  let busMode: BusMode = "normal";
  let busModeKnown = false;
  let responseMs: number | null = null;
  let servos: ServoTelemetry[] = [];
  let eepromReadState: EepromReadState | null = null;
  let socket: WebSocket | undefined;

  function isServoTelemetry(value: unknown): value is ServoTelemetry {
    if (typeof value !== "object" || value === null) return false;
    const servo = value as Record<string, unknown>;
    const hasValidModeState =
      (typeof servo.mode === "number" &&
        Number.isInteger(servo.mode) &&
        servo.mode >= 0 &&
        servo.mode <= 255 &&
        typeof servo.mode_valid === "boolean") ||
      (servo.mode === undefined && servo.mode_valid === undefined);
    return typeof servo.id === "number" &&
      typeof servo.model_l === "number" &&
      typeof servo.model_h === "number" &&
      typeof servo.model_valid === "boolean" &&
      hasValidModeState &&
      typeof servo.position === "number" &&
      typeof servo.speed === "number" &&
      typeof servo.load === "number" &&
      typeof servo.current === "number" &&
      typeof servo.voltage === "number" &&
      typeof servo.temperature === "number" &&
      typeof servo.torque_enabled === "boolean" &&
      typeof servo.moving === "boolean" &&
      typeof servo.telemetry_valid === "boolean" &&
      typeof servo.telemetry_updated_at_ms === "number" &&
      typeof servo.ram_registers_hex === "string" &&
      servo.ram_registers_hex.length === RAM_REGISTER_HEX_LENGTH &&
      /^[0-9A-F]+$/.test(servo.ram_registers_hex);
  }

  function setView(
    view: DeviceView,
    servoId: number | null = null,
    servoDetailView: ServoDetailViewMode = "telemetry",
    setup = false
  ) {
    activeView = view;
    servoSetupOpen = view === "servos" && setup;
    selectedServoId = view === "servos" ? servoId : null;
    selectedServoDetailView = view === "servos" && servoId !== null
      ? servoDetailView
      : "telemetry";
    if (view === "settings") settingsMounted = true;
  }

  function pathForView(view: DeviceView): string {
    if (view === "settings") return "/settings";
    if (view === "servos") return "/servos";
    if (view === "mode") return "/mode";
    if (view === "log") return "/log";
    return "/";
  }

  function openView(view: DeviceView) {
    const path = pathForView(view);
    if (window.location.pathname !== path) {
      window.history.pushState(null, "", path);
    }
    setView(view);
  }

  function openServoConfig(servoId: number) {
    const path = `/servos/${servoId}`;
    if (window.location.pathname !== path) {
      window.history.pushState(null, "", path);
    }
    setView("servos", servoId);
  }

  function openServoDetailView(servoId: number, detailView: ServoDetailViewMode) {
    const path = detailView === "telemetry"
      ? `/servos/${servoId}`
      : `/servos/${servoId}/${detailView}`;
    if (window.location.pathname !== path) {
      window.history.pushState(null, "", path);
    }
    setView("servos", servoId, detailView);
  }


  function openServos() {
    openView("servos");
  }

  function syncViewFromPath() {
    const route = routeFromPath(window.location.pathname);
    if (window.location.pathname !== route.path) {
      window.history.replaceState(null, "", route.path);
    }
    setView(route.view, route.servoId, route.servoDetailView, route.setup === true);
  }

  function openServoSetup() {
    if (window.location.pathname !== "/servos/setup") {
      window.history.pushState(null, "", "/servos/setup");
    }
    setView("servos", null, "telemetry", true);
  }

  function isStatusMessage(value: unknown): value is StatusMessage {
    if (typeof value !== "object" || value === null) return false;
    const message = value as Record<string, unknown>;
    return message.type === "status" &&
      typeof message.uptime_ms === "number" &&
    typeof message.bus_utilization_percent === "number" &&
    typeof message.bus_rx_bytes_per_second === "number" &&
    typeof message.bus_tx_bytes_per_second === "number" &&
      (message.bus_mode === undefined || isBusMode(message.bus_mode)) &&
      Array.isArray(message.servos) &&
      message.servos.every(isServoTelemetry);
  }

  function isPongMessage(value: unknown): value is { type: "pong" } {
    return typeof value === "object" && value !== null &&
      (value as Record<string, unknown>).type === "pong";
  }

  function isEepromRegisterValue(value: unknown): value is RegisterValue {
    if (typeof value !== "object" || value === null) return false;
    const register = value as Record<string, unknown>;
    return typeof register.address === "number" &&
      Number.isInteger(register.address) &&
      register.address >= 0 &&
      register.address <= 255 &&
      typeof register.value === "number" &&
      Number.isInteger(register.value) &&
      register.value >= 0 &&
      register.value <= 255;
  }

  function isEepromRegistersMessage(value: unknown): value is EepromRegistersMessage {
    if (typeof value !== "object" || value === null) return false;
    const message = value as Record<string, unknown>;
    return message.type === "eeprom_registers" &&
      typeof message.servo_id === "number" &&
      Number.isInteger(message.servo_id) &&
      message.servo_id >= 0 &&
      message.servo_id <= 253 &&
      Array.isArray(message.registers) &&
      message.registers.length === EEPROM_REGISTER_BYTE_COUNT &&
      message.registers.every(isEepromRegisterValue);
  }

  function isEepromRegistersErrorMessage(value: unknown): value is EepromRegistersErrorMessage {
    if (typeof value !== "object" || value === null) return false;
    const message = value as Record<string, unknown>;
    return message.type === "eeprom_registers_error" &&
      typeof message.servo_id === "number" &&
      Number.isInteger(message.servo_id) &&
      message.servo_id >= 0 &&
      message.servo_id <= 253 &&
      typeof message.message === "string";
  }

  function isBusMode(value: unknown): value is BusMode {
    return value === "normal" || value === "passthrough" || value === "snoop";
  }

  function setBusMode(mode: BusMode) {
    // The board starts a fresh log for every mode session.
    if (busModeKnown && mode !== busMode) clearPacketLog(true);
    busMode = mode;
    busModeKnown = true;
    if (mode === "normal" && activeView === "log") {
      // Packets are only logged in passthrough and snoop mode.
      window.history.replaceState(null, "", "/");
      setView("status");
    }
    if (mode !== "normal") {
      eepromReadState = null;
      if (activeView === "servos") {
        // The servo bus belongs to another controller outside normal mode.
        window.history.replaceState(null, "", "/mode");
        setView("mode");
      }
    }
  }

  function requestRescan() {
    if (socket?.readyState === WebSocket.OPEN) {
      socket.send("rescan");
    }
  }

  function requestEepromRegisters(servoId: number) {
    const previousRead = eepromReadState?.servoId === servoId ? eepromReadState : null;
    if (socket?.readyState !== WebSocket.OPEN) {
      eepromReadState = {
        servoId,
        registers: previousRead?.registers ?? null,
        loading: false,
        error: "The device is offline. Reconnect before reading EEPROM registers."
      };
      return;
    }

    eepromReadState = {
      servoId,
      registers: previousRead?.registers ?? null,
      loading: true,
      error: null
    };
    socket.send(`eeprom:${servoId}`);
  }

  onMount(() => {
    let pingTimer: number | undefined;
    let logTimer: number | undefined;
    let logRequestPending = false;
    let logRequestedAt = 0;
    /* Closes the current socket and schedules a reconnect, even if the close handshake never completes. */
    let dropConnection: (() => void) | undefined;
    const PONG_TIMEOUT_MS = 6000;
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

    /* The packet log is fetched only while its page is open in passthrough or snoop mode. */
    function requestLog() {
      if (socket?.readyState !== WebSocket.OPEN) return;
      if (logRequestPending && performance.now() - logRequestedAt < 3000) return;
      if (activeView !== "log" || busMode === "normal") return;
      logRequestPending = true;
      logRequestedAt = performance.now();
      socket.send(`log:${currentLogSeq()}`);
    }

    function sendPing() {
      if (socket?.readyState !== WebSocket.OPEN) return;
      if (pingPending) {
        // A socket can stay "open" after the device or a proxy dropped it; no pong means it is dead.
        if (performance.now() - requestStartedAt > PONG_TIMEOUT_MS) dropConnection?.();
        return;
      }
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
      currentSocket.binaryType = "arraybuffer";
      socket = currentSocket;

      currentSocket.addEventListener("open", () => {
        connection = "Online";
        requestStatus();
        loadBoardHistory().catch((error: unknown) => console.warn("Telemetry history unavailable", error));
        sendPing();
        pingTimer = window.setInterval(sendPing, 2000);
        logRequestPending = false;
        logTimer = window.setInterval(requestLog, 300);
      });

      currentSocket.addEventListener("message", (event: MessageEvent) => {
        if (closed) return;
        try {
          if (event.data instanceof ArrayBuffer) {
            logRequestPending = false;
            if (applyLogFrame(event.data)) requestLog();
            return;
          }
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
          if (isEepromRegistersMessage(message)) {
            if (eepromReadState?.servoId !== message.servo_id) return;
            eepromReadState = {
              servoId: message.servo_id,
              registers: message.registers,
              loading: false,
              error: null
            };
            return;
          }
          if (isEepromRegistersErrorMessage(message)) {
            if (eepromReadState?.servoId !== message.servo_id) return;
            eepromReadState = {
              servoId: message.servo_id,
              registers: eepromReadState.registers,
              loading: false,
              error: message.message
            };
            return;
          }
          if (!isStatusMessage(message)) return;
          busRxBytesPerSecond = message.bus_rx_bytes_per_second;
          busTxBytesPerSecond = message.bus_tx_bytes_per_second;
          busUtilizationPercent = message.bus_utilization_percent;
          setBusMode(message.bus_mode ?? "normal");
          servos = message.servos;
          appendLiveSamples(message.uptime_ms, message.servos);
        } catch {
          connection = "Invalid response";
        }
      });

      let closed = false;
      function handleClose() {
        if (closed) return;
        closed = true;
        window.clearInterval(pingTimer);
        window.clearInterval(logTimer);
        logRequestPending = false;
        pingPending = false;
        if (eepromReadState?.loading) {
          eepromReadState = {
            ...eepromReadState,
            loading: false,
            error: "The connection closed before the EEPROM read completed."
          };
        }
        connection = "Offline";
        if (socket === currentSocket) socket = undefined;
        if (active) reconnectTimer = window.setTimeout(connect, 1500);
      }

      dropConnection = () => {
        currentSocket.close();
        handleClose();
      };
      currentSocket.addEventListener("close", handleClose);
      currentSocket.addEventListener("error", () => currentSocket.close());
    }

    connect();
    return () => {
      active = false;
      window.removeEventListener("popstate", syncViewFromPath);
      window.clearInterval(pingTimer);
      window.clearInterval(logTimer);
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
  <DeviceHeader {activeView} {connection} {busMode} {busModeKnown} onViewChange={openView} />

  {#if activeView === "status"}
    <StatusView {busRxBytesPerSecond} {busTxBytesPerSecond} {busUtilizationPercent} {responseMs} {servos} {connection} {busMode} onRescan={requestRescan} />
  {/if}

  {#if activeView === "mode"}
    <ModeView {connection} {busMode} {busModeKnown} {busRxBytesPerSecond} {busTxBytesPerSecond} {busUtilizationPercent} onChanged={setBusMode} />
  {/if}

  {#if activeView === "log"}
    <PacketLogView {connection} />
  {/if}

  {#if activeView === "servos" && busMode === "normal"}
    {#if servoSetupOpen}
      <ServoSetupView {connection} {servos} statusReceived={busModeKnown} onBack={openServos} />
    {:else if selectedServoId === null}
      <ServosView {servos} {connection} onRescan={requestRescan} onOpenServo={openServoConfig} onSetup={openServoSetup} />
    {:else}
      <ServoDetailView
        servoId={selectedServoId}
        servo={servos.find((item) => item.id === selectedServoId)}
        detailView={selectedServoDetailView}
        onDetailViewChange={(view) => {
          if (selectedServoId !== null) openServoDetailView(selectedServoId, view);
        }}
        onBack={openServos}
        {connection}
        eepromRegisters={eepromReadState?.servoId === selectedServoId
          ? eepromReadState.registers
          : null}
        eepromLoading={eepromReadState?.servoId === selectedServoId && eepromReadState.loading}
        eepromError={eepromReadState?.servoId === selectedServoId ? eepromReadState.error : null}
        onRefreshEeprom={requestEepromRegisters}
      />
    {/if}
  {/if}

  {#if settingsMounted}
    <div hidden={activeView !== "settings"}>
      <SettingsView {connection} {busMode} />
    </div>
  {/if}

  <footer class="footer">
    <span>ESP32 servo bus controller</span>
    <span class:online={connection === "Online"}>
      {#if busMode === "passthrough"}Servo passthrough{:else if busMode === "snoop"}Snooping {servos.length} {servos.length === 1 ? "servo" : "servos"}{:else}{servos.length} {servos.length === 1 ? "servo" : "servos"} on bus{/if} · {connection} <b></b>
    </span>
  </footer>
</main>
