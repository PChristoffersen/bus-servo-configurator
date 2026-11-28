<script lang="ts">
  export let uptimeMs: number | null;
  export let freeHeapBytes: number | null;
  export let responseMs: number | null;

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
</script>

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
