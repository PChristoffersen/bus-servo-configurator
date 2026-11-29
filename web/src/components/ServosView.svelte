<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";
  import ServoCard from "./ServoCard.svelte";
  import TorqueOffButton from "./TorqueOffButton.svelte";
  import type { ConnectionState, ServoTelemetry } from "../lib/device-types";

  export let servos: ServoTelemetry[];
  export let connection: ConnectionState;
  export let onRescan: () => void;
  export let onOpenServo: (servoId: number) => void;
  export let onSetup: () => void;
</script>

<section class="servo-telemetry servos-page" aria-labelledby="servos-heading">
  <div class="servo-list-heading">
    <div>
      <p class="eyebrow">Servo bus / management</p>
      <h3 id="servos-heading">Servos</h3>
    </div>
    <div class="servo-list-actions">
      <span>{servos.length} detected</span>
      <!-- Setup renumbers whichever servo answers, so it is only offered for a lone servo. -->
      {#if servos.length <= 1}
        <button class="text-button icon-text-button" type="button" onclick={onSetup} disabled={connection !== "Online"}>
          <MaterialIcon name="build" />
          Set up servo
        </button>
      {/if}
      <TorqueOffButton disabled={connection !== "Online"} />
      <button class="text-button" type="button" onclick={onRescan} disabled={connection !== "Online"}>
        Rescan bus
      </button>
    </div>
  </div>

  {#if servos.length === 0}
    <p class="servo-empty">No servos detected. Rescan the bus after connecting or powering a servo.</p>
  {:else}
    <div class="servo-grid">
      {#each servos as servo (servo.id)}
      <ServoCard {servo} {connection} showControls={true} compactTelemetry={true} showPositionGraphic={true} onOpenConfig={onOpenServo} />
      {/each}
    </div>
  {/if}
</section>
