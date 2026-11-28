<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";
  import RawRegisterView from "./RawRegisterView.svelte";
  import ServoCard from "./ServoCard.svelte";
  import type { ConnectionState, RegisterValue, ServoTelemetry } from "../lib/device-types";

  export let servoId: number;
  export let servo: ServoTelemetry | undefined;
  export let detailView: "telemetry" | "registers";
  export let onDetailViewChange: (view: "telemetry" | "registers") => void;
  export let onBack: () => void;
  export let connection: ConnectionState;
  export let eepromRegisters: RegisterValue[] | null;
  export let eepromLoading: boolean;
  export let eepromError: string | null;
  export let onRefreshEeprom: (servoId: number) => void;

</script>

<section class="servo-telemetry servo-detail-page" aria-labelledby="servo-detail-heading">
  <div class="servo-detail-heading">
    <button class="text-button servo-back-button" type="button" onclick={onBack}>
      <MaterialIcon name="arrow_back" />
      Back
    </button>
    <div>
      <p class="eyebrow">Servo configuration</p>
      <h2 id="servo-detail-heading">Servo {servoId}</h2>
    </div>
  </div>

  {#if servo}
    <div class="mode-tabs servo-detail-tabs" aria-label="Servo details view">
      <button
        class:active={detailView === "telemetry"}
        type="button"
        aria-pressed={detailView === "telemetry"}
        onclick={() => onDetailViewChange("telemetry")}
      >
        Telemetry
      </button>
      <button
        class:active={detailView === "registers"}
        type="button"
        aria-pressed={detailView === "registers"}
        onclick={() => onDetailViewChange("registers")}
      >
        Raw registers
      </button>
    </div>

    {#if detailView === "telemetry"}
      <div class="servo-detail-grid">
        <ServoCard {servo} />
        <section class="servo-control-placeholder" aria-labelledby="servo-controls-heading">
          <p class="eyebrow">Configuration</p>
          <h3 id="servo-controls-heading">Position control</h3>
          <p>Servo position controls will be available here.</p>
        </section>
      </div>
    {:else}
      <RawRegisterView
        {servo}
        {connection}
        {eepromRegisters}
        {eepromLoading}
        {eepromError}
        {onRefreshEeprom}
      />
    {/if}
  {:else}
    <p class="servo-empty">Servo {servoId} is not currently detected. Rescan the bus or return to the servo list.</p>
  {/if}
</section>
