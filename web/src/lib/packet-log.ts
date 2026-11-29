import { writable } from "svelte/store";

export type LogKind = "request" | "reply" | "bad_checksum" | "missing_reply" | "noise" | "dropped";
export type LogSource = "host" | "servo" | "bus";

export type LogEntry = {
  seq: number;
  kind: LogKind;
  source: LogSource;
  /* Board uptime in microseconds. */
  timeUs: number;
  /* Missing reply: window in ms. Noise: stray byte count. Dropped: packet count.
   * Bad checksum: checksum as received. Unused for requests and replies. */
  value: number;
  id: number;
  /* Instruction for requests and missing replies, status/error byte for replies. */
  code: number;
  params: number[];
  truncated: boolean;
  /* For replies: the request this reply follows, when it was logged just before. */
  request?: LogEntry;
};

export type LogState = {
  entries: LogEntry[];
  /* Entries the board overwrote before the browser fetched them. */
  missed: number;
  lastSeq: number;
};

const KINDS: LogKind[] = ["request", "reply", "bad_checksum", "missing_reply", "noise", "dropped"];
const SOURCES: LogSource[] = ["host", "servo", "bus"];
const MAX_ENTRIES = 20000;
const HEADER_SIZE = 14;
const ENTRY_HEADER_SIZE = 18;

export const INSTRUCTIONS: Record<number, string> = {
  0x01: "PING",
  0x02: "READ",
  0x03: "WRITE",
  0x04: "REG_WRITE",
  0x05: "ACTION",
  0x06: "RECOVERY",
  0x0a: "RESET",
  0x0b: "CALIBRATE",
  0x82: "SYNC_READ",
  0x83: "SYNC_WRITE"
};

/* Start addresses of STS/SMS registers, used to label reads and writes. */
const REGISTERS: Record<number, string> = {
  0: "firmware", 3: "model", 5: "ID", 6: "baud rate", 9: "min angle", 11: "max angle",
  16: "max torque", 21: "P", 22: "D", 23: "I", 26: "CW dead zone", 27: "CCW dead zone",
  31: "offset", 33: "mode", 40: "torque enable", 41: "acceleration", 42: "goal position",
  44: "goal time", 46: "goal speed", 48: "torque limit", 55: "lock", 56: "present position",
  58: "present speed", 60: "present load", 62: "voltage", 63: "temperature", 65: "status",
  66: "moving", 69: "current"
};

const STATUS_FLAGS: [number, string][] = [
  [1, "voltage"], [2, "encoder"], [4, "temperature"], [8, "overcurrent"], [16, "angle"], [32, "overload"]
];

let state: LogState = { entries: [], missed: 0, lastSeq: 0 };
export const packetLog = writable<LogState>(state);

let lastRequest: LogEntry | undefined;
/* After a mode change the board starts a new log; entries skipped then are not "missed". */
let resyncOnNextFrame = false;

export function instructionName(code: number): string {
  return INSTRUCTIONS[code] ?? `0x${hex(code)}`;
}

export function hex(value: number): string {
  return value.toString(16).toUpperCase().padStart(2, "0");
}

function hexBytes(bytes: number[]): string {
  return bytes.map(hex).join(" ");
}

function registerLabel(address: number): string {
  const name = REGISTERS[address];
  return name ? `${address} ${name}` : String(address);
}

export function statusFlagNames(code: number): string[] {
  return STATUS_FLAGS.filter(([bit]) => (code & bit) !== 0).map(([, name]) => name);
}

export function isProblem(entry: LogEntry): boolean {
  return entry.kind !== "request" && (entry.kind !== "reply" || entry.code !== 0);
}

export function clearPacketLog(newSession = false) {
  state = { entries: [], missed: 0, lastSeq: state.lastSeq };
  lastRequest = undefined;
  resyncOnNextFrame ||= newSession;
  packetLog.set(state);
}

/* Parse a binary "log:<seq>" response. Returns true when the board may have more entries. */
export function applyLogFrame(buffer: ArrayBuffer): boolean {
  const view = new DataView(buffer);
  if (view.byteLength < HEADER_SIZE || view.getUint8(0) !== 0x4c || view.getUint8(1) !== 1) return false;
  const firstSeq = view.getUint32(2, true);
  const boardLastSeq = view.getUint32(6, true);
  if (boardLastSeq < state.lastSeq) {
    /* The board restarted and its sequence started over; the old entries belong to another session. */
    state = { entries: [], missed: 0, lastSeq: 0 };
    lastRequest = undefined;
    resyncOnNextFrame = false;
    packetLog.set(state);
  }
  if (resyncOnNextFrame) {
    resyncOnNextFrame = false;
    state.lastSeq = Math.max(state.lastSeq, firstSeq - 1);
  }
  if (state.lastSeq > 0 && firstSeq > state.lastSeq + 1) {
    state.missed += firstSeq - state.lastSeq - 1;
    lastRequest = undefined;
  }

  const added: LogEntry[] = [];
  let offset = HEADER_SIZE;
  while (offset + ENTRY_HEADER_SIZE <= view.byteLength) {
    const count = view.getUint8(offset + 16);
    if (offset + ENTRY_HEADER_SIZE + count > view.byteLength) break;
    const entry: LogEntry = {
      seq: view.getUint32(offset, true),
      kind: KINDS[view.getUint8(offset + 4)] ?? "noise",
      source: SOURCES[view.getUint8(offset + 5)] ?? "bus",
      timeUs: view.getUint32(offset + 6, true) * 1000 + view.getUint16(offset + 10, true),
      value: view.getUint16(offset + 12, true),
      id: view.getUint8(offset + 14),
      code: view.getUint8(offset + 15),
      params: Array.from(new Uint8Array(buffer, offset + ENTRY_HEADER_SIZE, count)),
      truncated: (view.getUint8(offset + 17) & 1) !== 0
    };
    offset += ENTRY_HEADER_SIZE + count;
    if (entry.seq <= state.lastSeq) continue;
    if (entry.kind === "request") lastRequest = entry;
    if (entry.kind === "reply") entry.request = lastRequest;
    added.push(entry);
    state.lastSeq = entry.seq;
  }

  if (added.length > 0) {
    const entries = state.entries.concat(added);
    state = { ...state, entries: entries.length > MAX_ENTRIES ? entries.slice(-MAX_ENTRIES) : entries };
    packetLog.set(state);
  } else if (state.missed > 0) {
    packetLog.set({ ...state });
  }
  return state.lastSeq < boardLastSeq && added.length > 0;
}

export type ServoLogStats = {
  id: number;
  requests: number;
  replies: number;
  missing: number;
  errorReplies: number;
  /* Union of the error flags seen in this servo's replies. */
  flags: number;
};

export type BusLogStats = {
  servos: ServoLogStats[];
  broadcastRequests: number;
  badChecksums: number;
  noiseBytes: number;
  droppedPackets: number;
};

/* Totals per servo; bad frames are counted for the whole bus because their ID cannot be trusted. */
export function logStats(entries: LogEntry[]): BusLogStats {
  const servos = new Map<number, ServoLogStats>();
  const stats: BusLogStats = { servos: [], broadcastRequests: 0, badChecksums: 0, noiseBytes: 0, droppedPackets: 0 };
  const servo = (id: number) => {
    let item = servos.get(id);
    if (!item) {
      item = { id, requests: 0, replies: 0, missing: 0, errorReplies: 0, flags: 0 };
      servos.set(id, item);
    }
    return item;
  };
  for (const entry of entries) {
    switch (entry.kind) {
      case "request":
        if (entry.id === 0xfe) stats.broadcastRequests++;
        else servo(entry.id).requests++;
        break;
      case "reply": {
        const item = servo(entry.id);
        item.replies++;
        if (entry.code !== 0) {
          item.errorReplies++;
          item.flags |= entry.code;
        }
        break;
      }
      case "missing_reply":
        servo(entry.id).missing++;
        break;
      case "bad_checksum":
        stats.badChecksums++;
        break;
      case "noise":
        stats.noiseBytes += entry.value;
        break;
      case "dropped":
        stats.droppedPackets += entry.value;
        break;
    }
  }
  stats.servos = [...servos.values()].sort((a, b) => a.id - b.id);
  return stats;
}

export function currentLogSeq(): number {
  return state.lastSeq;
}

export type LogDecoded = {
  type: string;
  instruction: string;
  address: number | null;
  length: number | null;
  data: number[];
  detail: string;
};

/* Human-readable decoding of one entry. */
export function decodeEntry(entry: LogEntry): LogDecoded {
  const p = entry.params;
  const more = entry.truncated ? " …" : "";
  switch (entry.kind) {
    case "request": {
      const instruction = instructionName(entry.code);
      if ((entry.code === 0x02 || entry.code === 0x82) && p.length >= 2) {
        const ids = entry.code === 0x82 ? `, IDs ${p.slice(2).join(", ")}` : "";
        return { type: "Request", instruction, address: p[0], length: p[1], data: p.slice(2),
          detail: `${registerLabel(p[0])}, ${p[1]} bytes${ids}` };
      }
      if ((entry.code === 0x03 || entry.code === 0x04) && p.length >= 1) {
        return { type: "Request", instruction, address: p[0], length: p.length - 1, data: p.slice(1),
          detail: `${registerLabel(p[0])} ← ${hexBytes(p.slice(1))}${more}` };
      }
      if (entry.code === 0x83 && p.length >= 2) {
        const size = p[1] + 1;
        const ids: number[] = [];
        for (let i = 2; i + size <= p.length; i += size) ids.push(p[i]);
        return { type: "Request", instruction, address: p[0], length: p[1], data: p.slice(2),
          detail: `${registerLabel(p[0])}, ${p[1]} bytes to IDs ${ids.join(", ")}${more}` };
      }
      return { type: "Request", instruction, address: null, length: null, data: p,
        detail: p.length > 0 ? hexBytes(p) + more : "" };
    }
    case "reply": {
      const flags = statusFlagNames(entry.code);
      const request = entry.request;
      const address = request && (request.code === 0x02 || request.code === 0x82) && request.params.length >= 2
        ? request.params[0] : null;
      const parts: string[] = [];
      if (p.length > 0) parts.push(`${address !== null ? `${registerLabel(address)}: ` : ""}${hexBytes(p)}${more}`);
      if (flags.length > 0) parts.push(`error: ${flags.join(", ")}`);
      return { type: "Reply", instruction: request ? instructionName(request.code) : "", address,
        length: p.length, data: p, detail: parts.join(" · ") || "OK" };
    }
    case "missing_reply":
      return { type: "Missing reply", instruction: instructionName(entry.code), address: null, length: null,
        data: [], detail: `No reply within ${entry.value} ms` };
    case "bad_checksum":
      return { type: "Bad checksum", instruction: "", address: null, length: null, data: [entry.code, ...p],
        detail: `Received checksum ${hex(entry.value)}, data ${hexBytes([entry.code, ...p])}${more}` };
    case "noise":
      return { type: "Noise", instruction: "", address: null, length: null, data: [],
        detail: `${entry.value} bytes outside packet frames` };
    case "dropped":
      return { type: "Dropped", instruction: "", address: null, length: null, data: [],
        detail: `${entry.value} packets not decoded (board too busy)` };
  }
}

export function sourceLabel(source: LogSource): string {
  if (source === "host") return "PC → servo";
  if (source === "servo") return "servo → PC";
  return "bus";
}

function csvField(value: string | number | null): string {
  const text = value === null ? "" : String(value);
  return /[",\n]/.test(text) ? `"${text.replace(/"/g, '""')}"` : text;
}

export function entriesToCsv(entries: LogEntry[]): string {
  const header = ["seq", "time_s", "direction", "type", "id", "instruction", "error_flags",
    "address", "length", "data_hex", "detail"];
  const lines = [header.join(",")];
  for (const entry of entries) {
    const decoded = decodeEntry(entry);
    const hasId = entry.kind !== "noise" && entry.kind !== "dropped";
    lines.push([
      entry.seq,
      (entry.timeUs / 1e6).toFixed(6),
      sourceLabel(entry.source),
      decoded.type,
      hasId ? entry.id : null,
      decoded.instruction,
      entry.kind === "reply" ? statusFlagNames(entry.code).join(" ") : "",
      decoded.address,
      decoded.length,
      hexBytes(decoded.data),
      decoded.detail
    ].map(csvField).join(","));
  }
  return lines.join("\n") + "\n";
}
