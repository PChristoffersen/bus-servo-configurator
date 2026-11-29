<script lang="ts">
  export let times: number[];
  export let values: (number | null)[];
  export let startMs: number;
  export let endMs: number;
  export let label: string;
  export let format: (value: number) => string = (value) => String(Math.round(value));
  export let fixedMin: number | undefined = undefined;
  export let fixedMax: number | undefined = undefined;
  /* Always shown, but the axis still grows when values fall outside. */
  export let softMin: number | undefined = undefined;
  export let softMax: number | undefined = undefined;
  /* Non-fixed axis ends are rounded outwards to multiples of this. */
  export let step: number | undefined = undefined;
  export let sparkline = false;

  const WIDTH = 1000;
  const HEIGHT = 100;
  /* Samples further apart than this are not joined; the board records once per second. */
  const MAX_GAP_MS = 3000;

  type Range = { min: number; max: number };

  function visibleRange(times: number[], values: (number | null)[], startMs: number, endMs: number, fixedMin?: number, fixedMax?: number, softMin?: number, softMax?: number, step?: number): Range | null {
    let min = Infinity;
    let max = -Infinity;
    for (let i = 0; i < times.length; i++) {
      const value = values[i];
      if (value === null || times[i] < startMs || times[i] > endMs) continue;
      min = Math.min(min, value);
      max = Math.max(max, value);
    }
    if (min === Infinity) return null;
    min = fixedMin ?? Math.min(min, softMin ?? min);
    max = fixedMax ?? Math.max(max, softMax ?? max);
    if (step) {
      if (fixedMin === undefined) min = Math.floor(min / step + 1e-9) * step;
      if (fixedMax === undefined) max = Math.ceil(max / step - 1e-9) * step;
    }
    if (max - min < 1e-9) {
      min -= 1;
      max += 1;
    }
    return { min, max };
  }

  function buildPath(times: number[], values: (number | null)[], startMs: number, endMs: number, range: Range | null): string {
    if (!range || endMs <= startMs) return "";
    const span = endMs - startMs;
    const parts: string[] = [];
    let previousT: number | null = null;
    for (let i = 0; i < times.length; i++) {
      const t = times[i];
      const value = values[i];
      if (t < startMs || t > endMs) {
        previousT = null;
        continue;
      }
      if (value === null) {
        previousT = null;
        continue;
      }
      const x = ((t - startMs) / span) * WIDTH;
      const y = HEIGHT - ((value - range.min) / (range.max - range.min)) * HEIGHT;
      const join = previousT !== null && t - previousT <= MAX_GAP_MS;
      parts.push(`${join ? "L" : "M"}${x.toFixed(1)} ${y.toFixed(1)}`);
      if (!join) parts.push(`h0.01`);
      previousT = t;
    }
    return parts.join("");
  }

  function latest(times: number[], values: (number | null)[], startMs: number): number | null {
    for (let i = times.length - 1; i >= 0; i--) {
      if (times[i] < startMs) break;
      if (values[i] !== null) return values[i];
    }
    return null;
  }

  function spanLabel(ms: number): string {
    const seconds = Math.round(ms / 1000);
    if (seconds < 120) return `-${seconds} s`;
    return `-${Math.round(seconds / 60)} min`;
  }

  $: range = visibleRange(times, values, startMs, endMs, fixedMin, fixedMax, softMin, softMax, step);
  $: path = buildPath(times, values, startMs, endMs, range);
  $: current = latest(times, values, startMs);

  type Hover = { x: number; y: number; value: number; ageMs: number };

  /* Pointer position as a fraction of the plot width; the sample under it follows live updates. */
  let hoverFraction: number | null = null;

  function nearestSample(
    times: number[], values: (number | null)[], startMs: number, endMs: number,
    range: Range | null, fraction: number | null
  ): Hover | null {
    if (fraction === null || !range || endMs <= startMs) return null;
    const target = startMs + fraction * (endMs - startMs);
    let low = 0;
    let high = times.length;
    while (low < high) {
      const mid = (low + high) >> 1;
      if (times[mid] < target) low = mid + 1;
      else high = mid;
    }
    let best = -1;
    for (const step of [-1, 1]) {
      for (let i = step < 0 ? low - 1 : low; i >= 0 && i < times.length; i += step) {
        if (times[i] < startMs || times[i] > endMs) break;
        if (values[i] === null) continue;
        if (best < 0 || Math.abs(times[i] - target) < Math.abs(times[best] - target)) best = i;
        break;
      }
    }
    if (best < 0 || Math.abs(times[best] - target) > MAX_GAP_MS) return null;
    const value = values[best] as number;
    return {
      x: ((times[best] - startMs) / (endMs - startMs)) * 100,
      y: (1 - (value - range.min) / (range.max - range.min)) * 100,
      value,
      ageMs: endMs - times[best]
    };
  }

  function trackPointer(event: PointerEvent) {
    const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
    if (rect.width <= 0) return;
    hoverFraction = Math.min(1, Math.max(0, (event.clientX - rect.left) / rect.width));
  }

  function ageLabel(ms: number): string {
    return ms < 500 ? "now" : `${(ms / 1000).toFixed(ms < 10_000 ? 1 : 0)} s ago`;
  }

  $: hover = nearestSample(times, values, startMs, endMs, range, hoverFraction);
</script>

{#snippet hoverOverlay()}
  {#if hover}
    <div class="history-hover" aria-hidden="true">
      <span class="history-hover-line" style:left={`${hover.x}%`}></span>
      <span class="history-hover-dot" style:left={`${hover.x}%`} style:top={`${hover.y}%`}></span>
      <span
        class="history-hover-label"
        class:flip={hover.x > 70}
        style:left={`${hover.x}%`}
      ><strong>{format(hover.value)}</strong> {ageLabel(hover.ageMs)}</span>
    </div>
  {/if}
{/snippet}

{#if sparkline}
  <div
    class="history-sparkline history-hover-area"
    role="img"
    aria-label={label}
    onpointermove={trackPointer}
    onpointerdown={trackPointer}
    onpointerleave={() => (hoverFraction = null)}
  >
    <svg viewBox={`0 0 ${WIDTH} ${HEIGHT}`} preserveAspectRatio="none" aria-hidden="true">
      <path d={path} vector-effect="non-scaling-stroke" />
    </svg>
    {@render hoverOverlay()}
  </div>
{:else}
  <figure class="history-chart">
    <figcaption>
      <span>{label}</span>
      <strong>{current !== null ? format(current) : "--"}</strong>
    </figcaption>
    <div class="history-chart-plot">
      <div class="history-chart-y" aria-hidden="true">
        <span>{range ? format(range.max) : ""}</span>
        <span>{range ? format(range.min) : ""}</span>
      </div>
      <div
        class="history-chart-area history-hover-area"
        role="img"
        aria-label={`${label} history`}
        onpointermove={trackPointer}
        onpointerdown={trackPointer}
        onpointerleave={() => (hoverFraction = null)}
      >
        <svg viewBox={`0 0 ${WIDTH} ${HEIGHT}`} preserveAspectRatio="none" aria-hidden="true">
          <line x1="0" x2={WIDTH} y1="0" y2="0" vector-effect="non-scaling-stroke" />
          <line x1="0" x2={WIDTH} y1={HEIGHT / 2} y2={HEIGHT / 2} vector-effect="non-scaling-stroke" />
          <line x1="0" x2={WIDTH} y1={HEIGHT} y2={HEIGHT} vector-effect="non-scaling-stroke" />
          <path d={path} vector-effect="non-scaling-stroke" />
        </svg>
        {@render hoverOverlay()}
      </div>
    </div>
    <div class="history-chart-x" aria-hidden="true">
      <span>{spanLabel(endMs - startMs)}</span>
      <span>now</span>
    </div>
    {#if !range}
      <p class="history-chart-empty">No samples in this window</p>
    {/if}
  </figure>
{/if}
