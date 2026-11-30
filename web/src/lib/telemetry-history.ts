import { writable } from "svelte/store";
import type { ServoTelemetry, SniffedField } from "./device-types";

export type HistoryField = "position" | "load" | "current" | "temperature";
export const HISTORY_FIELDS: HistoryField[] = ["position", "load", "current", "temperature"];

/* Raw register units: position 0–4095 ticks, load ±1000 (0.1 %), current 6.5 mA per unit, temperature °C. */
export const HISTORY_AXES: Record<HistoryField, { fixedMin?: number; fixedMax?: number; softMin?: number; softMax?: number; step?: number }> = {
  position: { fixedMin: 0, fixedMax: 4095 },
  load: { fixedMin: -1000, fixedMax: 1000 },
  current: { softMin: 0, softMax: 100 / 6.5, step: 100 / 6.5 },
  temperature: { softMin: 20, softMax: 50, step: 10 }
};

/* Times are board uptime in milliseconds; null marks a sample without a fresh value. */
export type HistorySeries = {
  t: number[];
  position: (number | null)[];
  load: (number | null)[];
  current: (number | null)[];
  temperature: (number | null)[];
};

export type HistoryState = {
  /* Board uptime of the newest status message, used as the chart's "now". */
  nowMs: number;
  /* Interval between rows in the board's history (from its header). */
  intervalMs: number;
  servos: Map<number, HistorySeries>;
};

const DEFAULT_INTERVAL_MS = 1000;

/* Samples further apart than this are drawn as separate segments. */
export function historyMaxGapMs(intervalMs: number): number {
  return Math.max(3000, 3 * intervalMs);
}

const MAX_AGE_MS = 30 * 60 * 1000;
const MAX_POINTS = 20000;
const LIVE_MIN_INTERVAL_MS = 100;
const SNIFF_FRESH_MS = 1500;
const MISSING = -0x8000;
/* Status messages can be slightly older than a history response, so only a large jump back means a reboot. */
const REBOOT_DETECT_MS = 10_000;

export const telemetryHistory = writable<HistoryState>({ nowMs: 0, intervalMs: DEFAULT_INTERVAL_MS, servos: new Map() });

let state: HistoryState = { nowMs: 0, intervalMs: DEFAULT_INTERVAL_MS, servos: new Map() };
let loadGeneration = 0;

function emptySeries(): HistorySeries {
  return { t: [], position: [], load: [], current: [], temperature: [] };
}

function trim(series: HistorySeries, nowMs: number) {
  let drop = 0;
  while (drop < series.t.length && (series.t[drop] < nowMs - MAX_AGE_MS || series.t.length - drop > MAX_POINTS)) {
    drop++;
  }
  if (drop === 0) return;
  series.t.splice(0, drop);
  for (const field of HISTORY_FIELDS) series[field].splice(0, drop);
}

function publish() {
  state = { nowMs: state.nowMs, intervalMs: state.intervalMs, servos: state.servos };
  telemetryHistory.set(state);
}

export function resetHistory() {
  loadGeneration++;
  state = { nowMs: 0, intervalMs: state.intervalMs, servos: new Map() };
  telemetryHistory.set(state);
}

function liveValue(servo: ServoTelemetry, field: HistoryField): number | null {
  if (!servo.sniffed) return servo.telemetry_valid ? servo[field] : null;
  const age = servo.field_age_ms?.[field as SniffedField];
  return age !== undefined && age <= SNIFF_FRESH_MS ? servo[field] : null;
}

export function appendLiveSamples(uptimeMs: number, servos: ServoTelemetry[]) {
  if (uptimeMs + REBOOT_DETECT_MS < state.nowMs) {
    /* The board restarted; its buffer and timeline start over. */
    resetHistory();
  }
  state.nowMs = Math.max(state.nowMs, uptimeMs);
  for (const servo of servos) {
    let series = state.servos.get(servo.id);
    if (!series) {
      series = emptySeries();
      state.servos.set(servo.id, series);
    }
    const last = series.t.length > 0 ? series.t[series.t.length - 1] : -Infinity;
    if (uptimeMs - last < LIVE_MIN_INTERVAL_MS) continue;
    const values = HISTORY_FIELDS.map((field) => liveValue(servo, field));
    if (values.every((value) => value === null)) continue;
    series.t.push(uptimeMs);
    HISTORY_FIELDS.forEach((field, index) => series![field].push(values[index]));
    trim(series, uptimeMs);
  }
  publish();
}

/* Binary format of GET /api/servos/history (little-endian):
 * u8 version, u8 servo count, u16 interval ms, u16 rows, u32 board uptime ms, u8 ids[count],
 * then rows oldest first: u32 uptime ms, per servo i16 position, load, current, temperature (INT16_MIN = missing). */
function parseHistory(buffer: ArrayBuffer): { nowMs: number; intervalMs: number; servos: Map<number, HistorySeries> } {
  const view = new DataView(buffer);
  if (view.byteLength < 10 || view.getUint8(0) !== 2) throw new Error("Unsupported history format");
  const count = view.getUint8(1);
  const intervalMs = view.getUint16(2, true) || DEFAULT_INTERVAL_MS;
  const rows = view.getUint16(4, true);
  const nowMs = view.getUint32(6, true);
  const ids: number[] = [];
  for (let i = 0; i < count; i++) ids.push(view.getUint8(10 + i));
  const valuesSize = HISTORY_FIELDS.length * 2;
  const rowSize = 4 + count * valuesSize;
  const offset = 10 + count;
  if (view.byteLength < offset + rows * rowSize) throw new Error("Truncated history");

  const servos = new Map<number, HistorySeries>(ids.map((id) => [id, emptySeries()]));
  for (let row = 0; row < rows; row++) {
    const base = offset + row * rowSize;
    const t = view.getUint32(base, true);
    ids.forEach((id, index) => {
      const series = servos.get(id)!;
      series.t.push(t);
      HISTORY_FIELDS.forEach((field, fieldIndex) => {
        const value = view.getInt16(base + 4 + index * valuesSize + fieldIndex * 2, true);
        series[field].push(value === MISSING ? null : value);
      });
    });
  }
  return { nowMs, intervalMs, servos };
}

/* Load the board's coarse history and put it in front of the live samples collected so far. */
export async function loadBoardHistory() {
  const generation = ++loadGeneration;
  const response = await fetch("/api/servos/history", { cache: "no-store" });
  if (!response.ok) throw new Error(`History request failed (${response.status})`);
  const board = parseHistory(await response.arrayBuffer());
  if (generation !== loadGeneration) return;
  if (board.nowMs + REBOOT_DETECT_MS < state.nowMs) return;

  for (const [id, boardSeries] of board.servos) {
    const live = state.servos.get(id);
    if (live && live.t.length > 0) {
      const boardEnd = boardSeries.t.length > 0 ? boardSeries.t[boardSeries.t.length - 1] : -Infinity;
      const keep = live.t.findIndex((t) => t > boardEnd);
      if (keep >= 0) {
        boardSeries.t.push(...live.t.slice(keep));
        for (const field of HISTORY_FIELDS) boardSeries[field].push(...live[field].slice(keep));
      }
    }
    trim(boardSeries, Math.max(board.nowMs, state.nowMs));
    state.servos.set(id, boardSeries);
  }
  state.nowMs = Math.max(state.nowMs, board.nowMs);
  state.intervalMs = board.intervalMs;
  publish();
}
