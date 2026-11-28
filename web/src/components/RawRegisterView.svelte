<script lang="ts">
  import { onMount } from "svelte";
  import MaterialIcon from "./MaterialIcon.svelte";
  import type { ConnectionState, RegisterValue, ServoTelemetry } from "../lib/device-types";

  type RegisterEncoding = "signed15" | "signed10";
  type RegisterDefinition = {
    address: number;
    size: 1 | 2;
    name: string;
    encoding?: RegisterEncoding;
  };
  type RegisterTableRow = {
    address: string;
    name: string;
    raw: string;
    decimal: string;
  };

  export let servo: ServoTelemetry;
  export let connection: ConnectionState;
  export let eepromRegisters: RegisterValue[] | null;
  export let eepromLoading: boolean;
  export let eepromError: string | null;
  export let onRefreshEeprom: (servoId: number) => void;

  const RAM_REGISTER_START = 0x28;
  const RAM_REGISTER_DEFINITIONS: RegisterDefinition[] = [
    { address: 0x28, size: 1, name: "Torque Enable" },
    { address: 0x29, size: 1, name: "Acceleration" },
    { address: 0x2a, size: 2, name: "Goal Position" },
    { address: 0x2c, size: 2, name: "Goal Time" },
    { address: 0x2e, size: 2, name: "Goal Speed" },
    { address: 0x30, size: 2, name: "Torque Limit" },
    { address: 0x32, size: 1, name: "Not listed in reference" },
    { address: 0x33, size: 1, name: "Not listed in reference" },
    { address: 0x34, size: 1, name: "Not listed in reference" },
    { address: 0x35, size: 1, name: "Not listed in reference" },
    { address: 0x36, size: 1, name: "Not listed in reference" },
    { address: 0x37, size: 1, name: "Lock" },
    { address: 0x38, size: 2, name: "Present Position", encoding: "signed15" },
    { address: 0x3a, size: 2, name: "Present Speed", encoding: "signed15" },
    { address: 0x3c, size: 2, name: "Present Load", encoding: "signed10" },
    { address: 0x3e, size: 1, name: "Present Voltage" },
    { address: 0x3f, size: 1, name: "Present Temperature" },
    { address: 0x40, size: 1, name: "Async Write Flag" },
    { address: 0x41, size: 1, name: "Servo Status" },
    { address: 0x42, size: 1, name: "Moving" },
    { address: 0x43, size: 1, name: "Not listed in reference" },
    { address: 0x44, size: 1, name: "Not listed in reference" },
    { address: 0x45, size: 2, name: "Present Current", encoding: "signed15" }
  ];
  const EEPROM_REGISTER_DEFINITIONS: RegisterDefinition[] = [
    { address: 0x00, size: 1, name: "Firmware Major" },
    { address: 0x01, size: 1, name: "Firmware Minor" },
    { address: 0x03, size: 1, name: "Servo Major" },
    { address: 0x04, size: 1, name: "Servo Minor" },
    { address: 0x05, size: 1, name: "ID" },
    { address: 0x06, size: 1, name: "Baud Rate" },
    { address: 0x07, size: 1, name: "Return Delay" },
    { address: 0x08, size: 1, name: "Response Level" },
    { address: 0x09, size: 2, name: "Min Angle Limit" },
    { address: 0x0b, size: 2, name: "Max Angle Limit" },
    { address: 0x0d, size: 1, name: "Max Temp Limit" },
    { address: 0x0e, size: 1, name: "Max Voltage Limit" },
    { address: 0x0f, size: 1, name: "Min Voltage Limit" },
    { address: 0x10, size: 2, name: "Max Torque Limit" },
    { address: 0x12, size: 1, name: "Phase" },
    { address: 0x13, size: 1, name: "Unload Condition" },
    { address: 0x14, size: 1, name: "LED Alarm" },
    { address: 0x15, size: 1, name: "P Coefficient" },
    { address: 0x16, size: 1, name: "D Coefficient" },
    { address: 0x17, size: 1, name: "I Coefficient" },
    { address: 0x18, size: 2, name: "Min Startup Force" },
    { address: 0x1a, size: 1, name: "CW Dead Zone" },
    { address: 0x1b, size: 1, name: "CCW Dead Zone" },
    { address: 0x1c, size: 2, name: "Protection Current" },
    { address: 0x1e, size: 1, name: "Angular Resolution" },
    { address: 0x1f, size: 2, name: "Position Offset" },
    { address: 0x21, size: 1, name: "Mode" },
    { address: 0x22, size: 1, name: "Protection Torque" },
    { address: 0x23, size: 1, name: "Protection Time" },
    { address: 0x24, size: 1, name: "Overload Torque" }
  ];

  let ramRegisterRows: RegisterTableRow[] = [];
  let eepromRegisterRows: RegisterTableRow[] = [];

  $: ramRegisterRows = buildRows(RAM_REGISTER_DEFINITIONS, (address) => {
    const offset = address - RAM_REGISTER_START;
    const raw = servo.ram_registers_hex.slice(offset * 2, offset * 2 + 2);
    return raw.length === 2 ? Number.parseInt(raw, 16) : undefined;
  });
  $: eepromRegisterRows = eepromRegisters
    ? buildRows(EEPROM_REGISTER_DEFINITIONS, (address) =>
        eepromRegisters.find((register) => register.address === address)?.value)
    : [];

  onMount(() => {
    if (!eepromLoading) onRefreshEeprom(servo.id);
  });

  function hex(value: number, width = 2): string {
    return `0x${value.toString(16).padStart(width, "0").toUpperCase()}`;
  }

  function buildRows(
    definitions: RegisterDefinition[],
    readByte: (address: number) => number | undefined
  ): RegisterTableRow[] {
    return definitions.map((definition) => {
      const bytes = Array.from({ length: definition.size }, (_, offset) =>
        readByte(definition.address + offset));
      const hasAllBytes = bytes.every((value): value is number => value !== undefined);
      if (!hasAllBytes) {
        return {
          address: hex(definition.address),
          name: definition.name,
          raw: "--",
          decimal: "--"
        };
      }

      const rawValue = bytes[0] | ((bytes[1] ?? 0) << 8);
      const decimalValue = definition.encoding === "signed15" && (rawValue & 0x8000) !== 0
        ? -(rawValue & 0x7fff)
        : definition.encoding === "signed10" && (rawValue & 0x0400) !== 0
          ? -(rawValue & 0x03ff)
          : rawValue;

      return {
        address: hex(definition.address),
        name: definition.name,
        raw: bytes.map((value) => hex(value)).join(" "),
        decimal: String(decimalValue)
      };
    });
  }
</script>

<div class="raw-register-panels">
  <section class="raw-register-panel" aria-labelledby="eeprom-registers-heading">
    <div class="raw-register-panel-heading">
      <div>
        <p class="eyebrow">Non-Volatile</p>
        <h3 id="eeprom-registers-heading">EEPROM registers</h3>
      </div>
      <button
        class="text-button register-refresh-button"
        type="button"
        disabled={eepromLoading || connection !== "Online"}
        aria-label={eepromLoading
          ? "Reading EEPROM registers"
          : eepromRegisters
            ? "Refresh EEPROM registers"
            : "Read EEPROM registers"}
        onclick={() => onRefreshEeprom(servo.id)}
      >
        <MaterialIcon name="refresh" />
      </button>
    </div>
    <p class="register-description">
      Multi-byte raw values are shown low byte first.
    </p>

    {#if eepromLoading}
      <p class="register-message" role="status">Reading EEPROM registers...</p>
    {/if}
    {#if eepromError}
      <p class="register-error" role="alert">
        {eepromError}{eepromRegisters ? " Showing the previous successful read." : ""}
      </p>
    {/if}
    {#if eepromRegisters}
      <div class="register-table-wrap">
        <table class="register-table">
          <thead>
            <tr>
              <th scope="col">Addr</th>
              <th scope="col">Name</th>
              <th scope="col">Raw value(s)</th>
              <th scope="col">Decimal value</th>
            </tr>
          </thead>
          <tbody>
            {#each eepromRegisterRows as row (row.address)}
              <tr>
                <td class="register-address">{row.address}</td>
                <th scope="row">{row.name}</th>
                <td><code>{row.raw}</code></td>
                <td class="register-decimal">{row.decimal}</td>
              </tr>
            {/each}
          </tbody>
        </table>
      </div>
    {:else if !eepromLoading && !eepromError}
      <p class="register-message">EEPROM values have not been read yet.</p>
    {/if}
  </section>

  <section class="raw-register-panel" aria-labelledby="ram-registers-heading">
    <div class="raw-register-panel-heading">
      <div>
        <p class="eyebrow">Volatile</p>
        <h3 id="ram-registers-heading">RAM Registers</h3>
      </div>
      <span class:register-live={servo.telemetry_valid} class="register-freshness">
        {servo.telemetry_valid ? "Live" : servo.telemetry_updated_at_ms > 0 ? "Last sample" : "Waiting"}
      </span>
    </div>
    <p class="register-description">
      Multi-byte values show low byte first; signed feedback uses STS encoding.
    </p>

    {#if servo.telemetry_updated_at_ms === 0}
      <p class="register-message" role="status">No telemetry sample is available yet.</p>
    {:else}
      <div class="register-table-wrap">
        <table class="register-table">
          <thead>
            <tr>
              <th scope="col">Addr</th>
              <th scope="col">Name</th>
              <th scope="col">Raw value(s)</th>
              <th scope="col">Decimal value</th>
            </tr>
          </thead>
          <tbody>
            {#each ramRegisterRows as row (row.address)}
              <tr>
                <td class="register-address">{row.address}</td>
                <th scope="row">{row.name}</th>
                <td><code>{row.raw}</code></td>
                <td class="register-decimal">{row.decimal}</td>
              </tr>
            {/each}
          </tbody>
        </table>
      </div>
    {/if}
  </section>
</div>
