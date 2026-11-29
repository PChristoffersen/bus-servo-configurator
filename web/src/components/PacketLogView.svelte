<script lang="ts">
  import { tick } from "svelte";
  import MaterialIcon from "./MaterialIcon.svelte";
  import {
    clearPacketLog,
    decodeEntry,
    entriesToCsv,
    instructionName,
    isProblem,
    logStats,
    packetLog,
    statusFlagNames,
    sourceLabel,
    type LogEntry
  } from "../lib/packet-log";
  import type { ConnectionState } from "../lib/device-types";

  export let connection: ConnectionState;

  const MAX_ROWS = 500;

  let idFilter = "all";
  let instructionFilter = "all";
  let problemsOnly = false;
  let paused = false;
  let frozen: LogEntry[] = [];
  let tableWrap: HTMLDivElement | undefined;
  /* Follow new entries while scrolled to the bottom; stay put when scrolled up. */
  let followNewest = true;

  function trackScroll() {
    if (!tableWrap) return;
    followNewest = tableWrap.scrollTop + tableWrap.clientHeight >= tableWrap.scrollHeight - 24;
  }

  async function scrollToNewest() {
    await tick();
    if (tableWrap && followNewest) tableWrap.scrollTop = tableWrap.scrollHeight;
  }

  /* Requests and missing replies carry the instruction; replies take it from their request. */
  function entryInstruction(entry: LogEntry): number | null {
    if (entry.kind === "request" || entry.kind === "missing_reply") return entry.code;
    if (entry.kind === "reply") return entry.request?.code ?? null;
    return null;
  }

  function hasId(entry: LogEntry): boolean {
    return entry.kind !== "noise" && entry.kind !== "dropped";
  }

  function matches(entry: LogEntry, id: string, instruction: string, problems: boolean): boolean {
    if (problems && !isProblem(entry)) return false;
    if (id !== "all" && (!hasId(entry) || entry.id !== Number(id))) return false;
    if (instruction !== "all" && entryInstruction(entry) !== Number(instruction)) return false;
    return true;
  }

  function togglePause() {
    paused = !paused;
    if (paused) frozen = $packetLog.entries;
  }

  function clearLog() {
    clearPacketLog();
    frozen = [];
  }

  function download() {
    const blob = new Blob([entriesToCsv(filtered)], { type: "text/csv" });
    const url = URL.createObjectURL(blob);
    const link = document.createElement("a");
    const stamp = new Date().toISOString().replace(/[:.]/g, "-").slice(0, 19);
    link.href = url;
    link.download = `bus-log-${stamp}.csv`;
    link.click();
    URL.revokeObjectURL(url);
  }

  function formatTime(us: number): string {
    return (us / 1e6).toFixed(6);
  }

  $: source = paused ? frozen : $packetLog.entries;
  $: ids = [...new Set($packetLog.entries.filter(hasId).map((entry) => entry.id))].sort((a, b) => a - b);
  $: instructions = [...new Set($packetLog.entries.map(entryInstruction).filter((code) => code !== null))]
    .sort((a, b) => (a as number) - (b as number)) as number[];
  $: filtered = source.filter((entry) => matches(entry, idFilter, instructionFilter, problemsOnly));
  $: rows = filtered.slice(-MAX_ROWS);
  $: if (rows) void scrollToNewest();
  $: problemCount = $packetLog.entries.filter(isProblem).length;
  $: stats = logStats($packetLog.entries);
  /* IDs that never answered and were asked only once or twice are probes (e.g. a bus scan);
   * a servo that is polled repeatedly without answering stays visible. */
  const PROBE_MAX_REQUESTS = 2;
  $: listedServos = stats.servos.filter((item) => item.replies > 0 || item.requests > PROBE_MAX_REQUESTS);
  $: probedIds = stats.servos.filter((item) => item.replies === 0 && item.requests <= PROBE_MAX_REQUESTS);

  function replyRate(item: { replies: number; missing: number }): string {
    const expected = item.replies + item.missing;
    return expected === 0 ? "--" : `${Math.round((item.replies / expected) * 100)} %`;
  }

  /* 1, 2, 3, 5 -> "1–3, 5" */
  function formatIdRanges(ids: number[]): string {
    const parts: string[] = [];
    for (let i = 0; i < ids.length; i++) {
      let end = i;
      while (end + 1 < ids.length && ids[end + 1] === ids[end] + 1) end++;
      parts.push(end > i ? `${ids[i]}–${ids[end]}` : String(ids[i]));
      i = end;
    }
    return parts.join(", ");
  }

  function toggleIdFilter(id: number) {
    idFilter = idFilter === String(id) ? "all" : String(id);
  }
</script>

<section class="servo-telemetry packet-log" aria-labelledby="packet-log-heading">
  <div class="servo-list-heading">
    <div>
      <p class="eyebrow">Bus traffic</p>
      <h3 id="packet-log-heading">Packet log</h3>
    </div>
    <div class="servo-list-actions">
      <span>{$packetLog.entries.length} entries · {problemCount} {problemCount === 1 ? "problem" : "problems"}</span>
      <button class="text-button" type="button" onclick={togglePause} aria-pressed={paused}>
        <MaterialIcon name={paused ? "play_arrow" : "pause"} />
        {paused ? "Resume" : "Pause"}
      </button>
      <button class="text-button" type="button" onclick={clearLog} disabled={$packetLog.entries.length === 0}>
        <MaterialIcon name="delete" />
        Clear
      </button>
      <button class="text-button" type="button" onclick={download} disabled={filtered.length === 0}>
        <MaterialIcon name="download" />
        Download CSV
      </button>
    </div>
  </div>

  {#if connection !== "Online"}
    <p class="reading-note packet-log-note">Not connected; logging resumes when the device is back online.</p>
  {/if}

  {#if $packetLog.entries.length > 0}
    <div class="packet-log-stats">
      <table class="packet-log-table packet-log-stats-table">
        <thead>
          <tr>
            <th>Servo</th>
            <th>Requests</th>
            <th>Replies</th>
            <th>Missing</th>
            <th title="Replies divided by replies plus missing replies">Reply rate</th>
            <th>Error replies</th>
            <th>Error flags seen</th>
          </tr>
        </thead>
        <tbody>
          {#each listedServos as item (item.id)}
            <tr
              class:log-problem={item.missing > 0 || item.errorReplies > 0}
              class:selected={idFilter === String(item.id)}
              title="Show only this servo in the log"
              onclick={() => toggleIdFilter(item.id)}
            >
              <td>{item.id}</td>
              <td>{item.requests}</td>
              <td>{item.replies}</td>
              <td>{item.missing}</td>
              <td>{replyRate(item)}</td>
              <td>{item.errorReplies}</td>
              <td>{statusFlagNames(item.flags).join(", ")}</td>
            </tr>
          {/each}
        </tbody>
      </table>
      {#if probedIds.length > 0}
        <p class="reading-note packet-log-bus-stats">
          {probedIds.length} other {probedIds.length === 1 ? "ID was" : "IDs were"} probed without a reply
          (for example a bus scan): {formatIdRanges(probedIds.map((item) => item.id))}
        </p>
      {/if}
      <p class="reading-note packet-log-bus-stats">
        Whole bus: {stats.broadcastRequests} broadcast requests ·
        <span class:problem={stats.badChecksums > 0}>{stats.badChecksums} bad checksums</span> ·
        <span class:problem={stats.noiseBytes > 0}>{stats.noiseBytes} stray bytes</span> ·
        <span class:problem={stats.droppedPackets > 0}>{stats.droppedPackets} packets not decoded</span>
      </p>
    </div>
  {/if}

  <div class="packet-log-filters">
    <label class="field">
      <span>Servo ID</span>
      <select bind:value={idFilter}>
        <option value="all">All</option>
        {#each ids as id (id)}
          <option value={String(id)}>{id === 254 ? "254 (broadcast)" : id}</option>
        {/each}
      </select>
    </label>
    <label class="field">
      <span>Instruction</span>
      <select bind:value={instructionFilter}>
        <option value="all">All</option>
        {#each instructions as code (code)}
          <option value={String(code)}>{instructionName(code)}</option>
        {/each}
      </select>
    </label>
    <label class="packet-log-check">
      <input type="checkbox" bind:checked={problemsOnly} />
      Problems only
    </label>
  </div>

  {#if $packetLog.missed > 0}
    <p class="reading-note packet-log-note">
      {$packetLog.missed} entries were overwritten on the board before this page fetched them.
    </p>
  {/if}

  {#if rows.length === 0}
    <p class="servo-empty">
      {$packetLog.entries.length === 0 ? "No packets logged yet." : "No packets match the filters."}
    </p>
  {:else}
    <div class="packet-log-table-wrap" bind:this={tableWrap} onscroll={trackScroll}>
      <table class="packet-log-table">
        <thead>
          <tr>
            <th>Time (s)</th>
            <th>Direction</th>
            <th>Type</th>
            <th>ID</th>
            <th>Instruction</th>
            <th>Details</th>
          </tr>
        </thead>
        <tbody>
          {#each rows as entry (entry.seq)}
            {@const decoded = decodeEntry(entry)}
            <tr class={`log-${entry.kind}`} class:log-problem={isProblem(entry)}>
              <td>{formatTime(entry.timeUs)}</td>
              <td>{sourceLabel(entry.source)}</td>
              <td>{decoded.type}</td>
              <td>{hasId(entry) ? entry.id : ""}</td>
              <td>{decoded.instruction}</td>
              <td class="packet-log-detail">{decoded.detail}</td>
            </tr>
          {/each}
        </tbody>
      </table>
    </div>
    {#if filtered.length > MAX_ROWS}
      <p class="reading-note">Showing the newest {MAX_ROWS} of {filtered.length}; the download includes all of them.</p>
    {/if}
  {/if}
</section>
