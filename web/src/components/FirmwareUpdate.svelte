<script lang="ts">
  import type { ConnectionState, FirmwareInfo } from "../lib/device-types";

  export let connection: ConnectionState;
  export let firmware: FirmwareInfo;
  export let onUpdated: () => void;

  type Phase = "idle" | "uploading" | "restarting";

  let fileInput: HTMLInputElement;
  let file: File | null = null;
  let phase: Phase = "idle";
  let progress = 0;
  let message = "";
  let errorMessage = "";
  let sawDisconnect = false;

  $: if (phase === "restarting" && connection !== "Online") sawDisconnect = true;
  $: if (phase === "restarting" && sawDisconnect && connection === "Online") finishRestart();

  function finishRestart() {
    phase = "idle";
    sawDisconnect = false;
    message = "Device restarted. Check the version above to confirm the new firmware is running.";
    onUpdated();
  }

  function formatSize(bytes: number): string {
    return `${(bytes / 1024 / 1024).toFixed(2)} MB`;
  }

  function selectFile(event: Event) {
    file = (event.currentTarget as HTMLInputElement).files?.[0] ?? null;
    message = "";
    errorMessage = "";
    if (file && firmware.firmware_max_size > 0 && file.size > firmware.firmware_max_size) {
      errorMessage = `The file is ${formatSize(file.size)}; at most ${formatSize(firmware.firmware_max_size)} fits.`;
    }
  }

  function upload() {
    if (!file) return;
    if (!window.confirm(`Install ${file.name} and restart the device?`)) return;
    phase = "uploading";
    progress = 0;
    message = "";
    errorMessage = "";

    // XMLHttpRequest reports upload progress; fetch does not.
    const request = new XMLHttpRequest();
    request.open("POST", "/api/system/firmware");
    request.setRequestHeader("Content-Type", "application/octet-stream");
    request.upload.onprogress = (event) => {
      if (event.lengthComputable) progress = event.loaded / event.total;
    };
    request.onload = () => {
      let result: { error?: string; version?: string } = {};
      try { result = JSON.parse(request.responseText); } catch { /* not JSON */ }
      if (request.status >= 200 && request.status < 300) {
        phase = "restarting";
        sawDisconnect = false;
        message = `Firmware ${result.version ?? ""} installed. Restarting the device...`;
        file = null;
        fileInput.value = "";
      } else {
        phase = "idle";
        errorMessage = result.error || `Update failed (HTTP ${request.status}).`;
      }
    };
    request.onerror = () => {
      phase = "idle";
      errorMessage = "Upload failed. Check the connection and try again.";
    };
    request.send(file);
  }
</script>

<section class="firmware-section" aria-labelledby="firmware-heading">
  <div class="section-heading system-heading">
    <p class="eyebrow">04 / Firmware</p>
    <h3 id="firmware-heading">Update</h3>
  </div>
  <div class="firmware-body">
    <dl class="firmware-info">
      <div><dt>Version</dt><dd>{firmware.firmware_version}</dd></div>
      <div><dt>Build</dt><dd>{firmware.firmware_build_id}</dd></div>
      <div><dt>ESP-IDF</dt><dd>{firmware.firmware_idf_version}</dd></div>
      <div><dt>Running from</dt><dd>{firmware.firmware_partition}</dd></div>
    </dl>
    <div class="firmware-actions">
      <!-- The native input is hidden; the label is the visible, themed button. -->
      <label class="text-button firmware-file-button" class:disabled={phase !== "idle"}>
        <input bind:this={fileInput} class="firmware-file" type="file" accept=".bin,application/octet-stream"
          onchange={selectFile} disabled={phase !== "idle"} />
        Choose file
      </label>
      <span class="firmware-file-name" class:empty={!file}>{file ? file.name : "No file selected"}</span>
    </div>
    <p class="field-caption">
      Select <code>bus-servo-configurator.bin</code> from the build folder.
    </p>
    {#if phase === "uploading"}
      <progress class="firmware-progress" max="1" value={progress}></progress>
    {/if}
    <div class="form-actions">
      <button class="primary-button" type="button" onclick={upload}
        disabled={!file || phase !== "idle" || connection !== "Online" || errorMessage !== ""}>
        {phase !== "uploading" ? "Install update"
          : progress < 1 ? `Uploading ${Math.round(progress * 100)}%` : "Installing..."}
      </button>
      {#if message}<p class="form-message" role="status">{message}</p>{/if}
    </div>
    {#if errorMessage}<p class="notice error" role="alert">{errorMessage}</p>{/if}
  </div>
</section>
