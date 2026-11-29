<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";
  import { SERVO_BAUD_RATES } from "../lib/servo-baud-rates";
  import type { ConnectionState, ServoTelemetry } from "../lib/device-types";

  export let connection: ConnectionState;
  export let servos: ServoTelemetry[];
  export let onBack: () => void;
  // The servo count is only meaningful once the device has sent a status message.
  export let statusReceived: boolean;

  type SetupServo = {
    id: number;
    baud_rate_code: number;
    baud_rate: number;
    model_valid: boolean;
    model_l: number;
    model_h: number;
  };
  type Step = "search" | "configure" | "done";

  let step: Step = "search";
  let searching = false;
  let applying = false;
  let searchedAllRates = false;
  let found: SetupServo | null = null;
  let result: SetupServo | null = null;
  let errorMessage = "";
  // Number inputs bound with bind:value yield numbers once edited.
  let newId: string | number = "";
  let newBaudCode = "0";
  let busBaudRate: number | null = null;
  let autoSearched = false;

  $: if (!autoSearched && statusReceived && connection === "Online") {
    autoSearched = true;
    void loadBusBaudRate().then(search);
  }

  $: busBaudCode = SERVO_BAUD_RATES.find((item) => item.rate === busBaudRate)?.code ?? null;
  $: newIdValue = Number(newId);
  $: newIdValid = String(newId).trim() !== "" && Number.isInteger(newIdValue) && newIdValue >= 0 && newIdValue <= 253;
  $: unchanged = found !== null && newIdValue === found.id && Number(newBaudCode) === found.baud_rate_code;
  $: tooManyServos = servos.length > 1;
  $: baudDiffersFromBus = busBaudCode !== null && Number(newBaudCode) !== busBaudCode;

  function formatBaud(rate: number): string {
    return `${rate.toLocaleString()} baud`;
  }

  async function postJson(path: string, body: unknown): Promise<SetupServo> {
    const response = await fetch(path, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body)
    });
    const payload = await response.json().catch(() => ({}));
    if (!response.ok) throw new Error(payload.error || `Request failed (HTTP ${response.status}).`);
    return payload as SetupServo;
  }

  async function loadBusBaudRate() {
    try {
      const response = await fetch("/api/settings", { cache: "no-store" });
      if (response.ok) busBaudRate = (await response.json()).servo_baud_rate ?? null;
    } catch {
      busBaudRate = null;
    }
  }

  async function search() {
    step = "search";
    found = null;
    result = null;
    errorMessage = "";
    if (tooManyServos) return;
    // Only sweep every baud rate when the normal scan found nothing at the bus rate.
    searchedAllRates = servos.length === 0;
    searching = true;
    try {
      found = await postJson("/api/servos/setup/find", { all_baud_rates: searchedAllRates });
      newId = String(found.id);
      newBaudCode = String(busBaudCode ?? found.baud_rate_code);
      step = "configure";
    } catch (error) {
      errorMessage = error instanceof Error ? error.message : "Servo search failed.";
    } finally {
      searching = false;
    }
  }

  async function apply(event: SubmitEvent) {
    event.preventDefault();
    if (!found || !newIdValid || unchanged) return;
    const targetBaud = SERVO_BAUD_RATES[Number(newBaudCode)].rate;
    const warning = baudDiffersFromBus
      ? ` The controller stays at ${formatBaud(busBaudRate ?? 0)}, so it will not see the servo until the bus baud rate matches.`
      : "";
    if (!window.confirm(`Change servo ${found.id} to ID ${newIdValue} at ${formatBaud(targetBaud)}?${warning}`)) return;
    applying = true;
    errorMessage = "";
    try {
      result = await postJson("/api/servos/setup/apply", {
        id: found.id,
        baud_rate_code: found.baud_rate_code,
        new_id: newIdValue,
        new_baud_rate_code: Number(newBaudCode)
      });
      step = "done";
    } catch (error) {
      errorMessage = error instanceof Error ? error.message : "Writing the servo failed.";
    } finally {
      applying = false;
    }
  }

</script>

<section class="servo-telemetry servo-detail-page" aria-labelledby="servo-setup-heading">
  <div class="servo-detail-heading">
    <button class="text-button servo-back-button" type="button" onclick={onBack}>
      <MaterialIcon name="arrow_back" />
      Back
    </button>
    <div>
      <p class="eyebrow">Servo setup</p>
      <h2 id="servo-setup-heading">Set ID &amp; baud rate</h2>
    </div>
  </div>

  <div class="servo-setup-layout">
    <section class="servo-config-card" aria-labelledby="setup-servo-heading">
      <div class="section-heading">
        <p class="eyebrow">01 / Connected servo</p>
        <h3 id="setup-servo-heading">
          {step === "done" ? "Updated" : found ? `Servo ${found.id}` : "Find servo"}
        </h3>
      </div>

      {#if tooManyServos}
        <p class="notice error" role="alert">
          {servos.length} servos are connected. Disconnect all but the servo you want to set up, then search again.
        </p>
      {:else if searching}
        <p class="register-message" role="status">
          {searchedAllRates ? "Searching every baud rate..." : "Searching at the bus baud rate..."}
        </p>
      {:else if step === "done" && result}
        <dl class="servo-values">
          <div><dt>ID</dt><dd>{result.id}</dd></div>
          <div><dt>Baud rate</dt><dd>{formatBaud(result.baud_rate)}</dd></div>
        </dl>
        <p class="form-message" role="status">
          Saved and verified.
          {#if busBaudRate !== null && result.baud_rate !== busBaudRate}
            The servo now runs at a different rate than the bus ({formatBaud(busBaudRate)}), so it will not
            appear in the servo list until they match.
          {/if}
        </p>
      {:else if found}
        <dl class="servo-values">
          <div><dt>ID</dt><dd>{found.id}</dd></div>
          <div><dt>Baud rate</dt><dd>{formatBaud(found.baud_rate)}</dd></div>
          <div><dt>Model</dt><dd>{found.model_valid ? `${found.model_h}.${found.model_l}` : "--"}</dd></div>
        </dl>
      {:else}
        <p class="register-message">
          Connect only the servo to set up. {servos.length === 0
            ? "No servo is detected at the bus baud rate, so every baud rate is searched."
            : ""}
        </p>
      {/if}

      {#if errorMessage}<p class="notice error" role="alert">{errorMessage}</p>{/if}

      <div class="form-actions">
        {#if step === "done"}
          <button class="primary-button" type="button" onclick={() => void search()} disabled={connection !== "Online"}>
            Set up next servo
          </button>
          <button class="text-button" type="button" onclick={onBack}>Done</button>
        {:else}
          <button class="text-button" type="button" onclick={() => void search()}
            disabled={searching || applying || tooManyServos || connection !== "Online"}>
            {found ? "Search again" : "Search"}
          </button>
        {/if}
      </div>
    </section>

    {#if step === "configure" && found}
      <section class="servo-config-card" aria-labelledby="setup-values-heading">
        <div class="section-heading">
          <p class="eyebrow">02 / New values</p>
          <h3 id="setup-values-heading">ID &amp; baud rate</h3>
        </div>
        <form class="settings-form" onsubmit={apply}>
          <div class="servo-config-fields">
            <label class="field">
              <span>New ID</span>
              <input bind:value={newId} type="number" min="0" max="253" step="1" required disabled={applying} />
            </label>
            <label class="field">
              <span>New baud rate</span>
              <select bind:value={newBaudCode} disabled={applying}>
                {#each SERVO_BAUD_RATES as option}
                  <option value={String(option.code)}>
                    {formatBaud(option.rate)}{option.code === busBaudCode ? " (bus)" : ""}
                  </option>
                {/each}
              </select>
            </label>
          </div>
          <p class="field-caption">
            {#if baudDiffersFromBus}
              This differs from the bus baud rate ({formatBaud(busBaudRate ?? 0)}); the controller will not see
              the servo afterwards unless the bus rate is changed in Settings.
            {:else}
              IDs 0-253. Each servo on a bus needs a unique ID. Torque is turned off while writing.
            {/if}
          </p>
          <div class="form-actions">
            <button class="primary-button" type="submit"
              disabled={applying || !newIdValid || unchanged || connection !== "Online"}>
              {applying ? "Writing..." : "Apply"}
            </button>
          </div>
        </form>
      </section>
    {/if}
  </div>
</section>
