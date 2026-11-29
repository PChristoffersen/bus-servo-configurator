<script lang="ts">
  import MaterialIcon from "./MaterialIcon.svelte";

  export let disabled = false;

  let pending = false;
  let error = "";

  async function disableAllTorque() {
    pending = true;
    error = "";
    try {
      const response = await fetch("/api/servos/torque_off_all", { method: "POST" });
      const result = await response.json().catch(() => ({}));
      if (!response.ok) throw new Error(result.error || "Unable to disable torque.");
    } catch (failure) {
      error = failure instanceof Error ? failure.message : "Unable to disable torque.";
    } finally {
      pending = false;
    }
  }
</script>

<button class="text-button torque-off-button" type="button" onclick={() => void disableAllTorque()}
  disabled={disabled || pending} title={error || "Disable torque on every servo on the bus"}>
  <MaterialIcon name="front_hand" />
  {pending ? "Disabling..." : "All torque off"}
</button>
{#if error}<span class="torque-off-error" role="alert">{error}</span>{/if}
