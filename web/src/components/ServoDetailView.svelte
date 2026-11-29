<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";
  import ServoConfigurationView from "./ServoConfigurationView.svelte";
  import RawRegisterView from "./RawRegisterView.svelte";
  import ServoHistoryView from "./ServoHistoryView.svelte";
  import type { ConnectionState, RegisterValue, ServoTelemetry } from "../lib/device-types";

  export let servoId: number;
  export let servo: ServoTelemetry | undefined;
  export let onServoIdChange: (servoId: number) => void;
  export let detailView: "telemetry" | "registers" | "history";
  export let onDetailViewChange: (view: "telemetry" | "registers" | "history") => void;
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

  <div class="mode-tabs servo-detail-tabs" aria-label="Servo details view">
    <button
      class:active={detailView === "telemetry"}
      type="button"
      aria-pressed={detailView === "telemetry"}
      onclick={() => onDetailViewChange("telemetry")}
    >
      Configuration
    </button>
    <button
      class:active={detailView === "registers"}
      type="button"
      aria-pressed={detailView === "registers"}
      onclick={() => onDetailViewChange("registers")}
    >
      Raw registers
    </button>
    <button
      class:active={detailView === "history"}
      type="button"
      aria-pressed={detailView === "history"}
      onclick={() => onDetailViewChange("history")}
    >
      History
    </button>
  </div>

  {#if detailView === "telemetry"}
    <ServoConfigurationView
      {servoId}
      {servo}
      servoDetected={servo !== undefined}
      {connection}
      {eepromRegisters}
      {eepromLoading}
      {eepromError}
      {onRefreshEeprom}
      {onServoIdChange}
    />
  {:else if detailView === "history"}
    <ServoHistoryView {servoId} />
  {:else if servo}
    <RawRegisterView
      {servo}
      {connection}
      {eepromRegisters}
      {eepromLoading}
      {eepromError}
      {onRefreshEeprom}
    />
  {:else}
    <p class="servo-empty">Servo {servoId} is not currently detected. Rescan the bus or return to the servo list.</p>
  {/if}
</section>
