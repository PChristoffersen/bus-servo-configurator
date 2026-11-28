<script lang="ts">
  export let position: number | null;
  export let label = "Servo position";

  const STEPS_PER_TURN = 4096;
  const CENTER_POSITION = 2048;
  // Horn geometry: hub radius and tip distance, measured from the test servo photo.
  const HUB_RADIUS = 72;
  const TIP_DISTANCE = 225;
  const tangentAngle = Math.acos(HUB_RADIUS / TIP_DISTANCE);
  const tangentX = (HUB_RADIUS * Math.cos(tangentAngle)).toFixed(1);
  const tangentY = (HUB_RADIUS * Math.sin(tangentAngle)).toFixed(1);
  const hornPath =
    `M ${TIP_DISTANCE} 0 L ${tangentX} ${tangentY} ` +
    `A ${HUB_RADIUS} ${HUB_RADIUS} 0 1 1 ${tangentX} -${tangentY} Z`;
  const hornScrews = [0, 90, 180, 270];
  const ticks = Array.from({ length: 16 }, (_, index) => index * 22.5);

  // Center position (2048) points the horn straight up; increasing position turns clockwise.
  $: degrees = position === null ? 0 : ((position - CENTER_POSITION) * 360) / STEPS_PER_TURN;
</script>

<svg
  class="servo-position-graphic"
  class:servo-position-unknown={position === null}
  viewBox="-240 -240 480 480"
  role="img"
  aria-label={position === null ? `${label} unavailable` : `${label} ${position}`}
>
  <g class="servo-dial" aria-hidden="true">
    <circle r={TIP_DISTANCE + 6} />
    {#each ticks as tick}
      <line
        y1={-(TIP_DISTANCE + 6)}
        y2={-(TIP_DISTANCE - (tick % 90 === 0 ? 14 : 6))}
        transform={`rotate(${tick})`}
        class:major={tick % 90 === 0}
      />
    {/each}
  </g>

  <g class="servo-body" aria-hidden="true">
    <rect class="servo-case" x="-88" y="-102" width="176" height="310" rx="9" />
    <rect class="servo-cap" x="-82" y="-96" width="164" height="168" rx="6" />
    <line class="servo-seam" x1="-88" y1="78" x2="88" y2="78" />
    {#each [[-70, -82], [70, -82], [-70, 192], [70, 192]] as [x, y]}
      <circle class="servo-case-screw" cx={x} cy={y} r="7" />
      <circle class="servo-case-screw-hole" cx={x} cy={y} r="3" />
    {/each}
    <g class="servo-label" transform="translate(-6 148)">
      <rect x="-36" y="-56" width="72" height="112" rx="3" />
      <line x1="-2" y1="-48" x2="-2" y2="48" />
      <text class="servo-label-brand" transform="translate(-12 0) rotate(-90)">BUS SERVO</text>
      <text class="servo-label-model" transform="translate(16 0) rotate(-90)">Smart Servo</text>
    </g>
  </g>

  <g class="servo-horn" style={`transform: rotate(${degrees - 90}deg)`} aria-hidden="true">
    <path class="servo-horn-shape" d={hornPath} />
    {#each hornScrews as angle}
      <g transform={`rotate(${angle}) translate(53 0)`}>
        <circle class="servo-horn-screw" r="14" />
        <circle class="servo-horn-screw-rim" r="10" />
        <path class="servo-horn-screw-socket" d="M 5 0 L 2.5 4.3 L -2.5 4.3 L -5 0 L -2.5 -4.3 L 2.5 -4.3 Z" />
      </g>
    {/each}
  </g>
</svg>

<style>
  .servo-position-graphic {
    display: block;
    width: 100%;
    max-width: 180px;
    height: auto;
    margin: 0 auto;
    overflow: visible;
  }

  .servo-dial circle { fill: none; stroke: var(--rule); stroke-width: 2; }
  .servo-dial line { stroke: var(--rule); stroke-width: 2; }
  .servo-dial line.major { stroke: #9aa393; stroke-width: 3; }

  .servo-case { fill: #1b1d1c; }
  .servo-cap { fill: #232625; stroke: #303432; stroke-width: 2; }
  .servo-seam { stroke: #0d0e0d; stroke-width: 3; }
  .servo-case-screw { fill: #3a3e3b; }
  .servo-case-screw-hole { fill: #121312; }
  .servo-label rect { fill: #151716; stroke: #4b504c; stroke-width: 2; }
  .servo-label line { stroke: #7d9c35; stroke-width: 1.5; }
  .servo-label text {
    font: 700 15px/1 ui-sans-serif, system-ui, sans-serif;
    text-anchor: middle;
    dominant-baseline: middle;
  }
  .servo-label-brand { fill: #a8c84a; letter-spacing: 1.5px; }
  .servo-label-model { fill: #7d9c35; font-style: italic; }

  .servo-horn {
    transition: transform 160ms ease-out;
  }
  .servo-horn-shape {
    fill: #e2333f;
    stroke: #b51f2c;
    stroke-width: 4;
    stroke-linejoin: round;
  }
  .servo-horn-screw { fill: #3d3a2f; }
  .servo-horn-screw-rim { fill: #2a2820; stroke: #6d6857; stroke-width: 2; }
  .servo-horn-screw-socket { fill: #0e0e0b; }

  .servo-position-unknown .servo-horn { opacity: 0.35; }

  @media (prefers-reduced-motion: reduce) {
    .servo-horn { transition: none; }
  }
</style>
