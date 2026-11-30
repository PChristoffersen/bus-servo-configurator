<script lang="ts">
  import HistoryChart from "./HistoryChart.svelte";
  import { HISTORY_AXES, historyMaxGapMs, telemetryHistory } from "../lib/telemetry-history";

  export let servoId: number;

  const WINDOWS = [
    { label: "1 min", ms: 60_000 },
    { label: "5 min", ms: 5 * 60_000 },
    { label: "15 min", ms: 15 * 60_000 },
    { label: "30 min", ms: 30 * 60_000 }
  ];

  let windowMs = WINDOWS[0].ms;

  $: series = $telemetryHistory.servos.get(servoId);
  $: endMs = $telemetryHistory.nowMs;
  $: startMs = endMs - windowMs;
  $: maxGapMs = historyMaxGapMs($telemetryHistory.intervalMs);
  $: intervalLabel = `${$telemetryHistory.intervalMs / 1000} s`;
</script>

<section class="servo-history" aria-label={`Telemetry history for servo ${servoId}`}>
  <div class="servo-history-toolbar">
    <div class="mode-tabs" aria-label="History window">
      {#each WINDOWS as option (option.ms)}
        <button
          class:active={windowMs === option.ms}
          type="button"
          aria-pressed={windowMs === option.ms}
          onclick={() => (windowMs = option.ms)}
        >
          {option.label}
        </button>
      {/each}
    </div>
    <p class="reading-note">Live detail since this page connected; older data is the board's {intervalLabel} history.</p>
  </div>

  {#if series && series.t.length > 0}
    <div class="servo-history-charts">
      <HistoryChart
        label="Position"
        times={series.t}
        values={series.position}
        {...HISTORY_AXES.position}
        {startMs}
        {endMs}
        {maxGapMs}
      />
      <HistoryChart
        label="Load"
        times={series.t}
        values={series.load}
        {...HISTORY_AXES.load}
        {startMs}
        {endMs}
        {maxGapMs}
        format={(value) => `${(value / 10).toFixed(1)} %`}
      />
      <HistoryChart
        label="Current"
        times={series.t}
        values={series.current}
        {...HISTORY_AXES.current}
        {startMs}
        {endMs}
        {maxGapMs}
        format={(value) => `${(value * 6.5).toFixed(0)} mA`}
      />
      <HistoryChart
        label="Temperature"
        times={series.t}
        values={series.temperature}
        {...HISTORY_AXES.temperature}
        {startMs}
        {endMs}
        {maxGapMs}
        format={(value) => `${value.toFixed(0)} °C`}
      />
    </div>
  {:else}
    <p class="servo-empty">No history recorded for servo {servoId} yet.</p>
  {/if}
</section>
