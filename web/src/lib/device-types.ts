export type ConnectionState = "Connecting" | "Online" | "Offline" | "Invalid response";
export type DeviceView = "status" | "servos" | "mode" | "log" | "settings";
export type BusMode = "normal" | "passthrough" | "snoop";

export type SniffedField =
  "torque_enabled" | "position" | "speed" | "load" |
  "voltage" | "temperature" | "moving" | "current" | "status";

export type ServoTelemetry = {
  id: number;
  model_l: number;
  model_h: number;
  model_valid: boolean;
  mode?: number;
  mode_valid?: boolean;
  position: number;
  speed: number;
  load: number;
  current: number;
  voltage: number;
  temperature: number;
  torque_enabled: boolean;
  moving: boolean;
  telemetry_valid: boolean;
  telemetry_updated_at_ms: number;
  ram_registers_hex: string;
  /* Servo status register bits (Feetech register 65); also the error byte of every reply. */
  status_flags?: number;
  /* Present in passthrough/snoop mode: values come only from replies to another controller's queries. */
  sniffed?: boolean;
  last_seen_age_ms?: number;
  field_age_ms?: Partial<Record<SniffedField, number>>;
};

export type RegisterValue = {
  address: number;
  value: number;
};

export type EepromRegistersMessage = {
  type: "eeprom_registers";
  servo_id: number;
  registers: RegisterValue[];
};

export type EepromRegistersErrorMessage = {
  type: "eeprom_registers_error";
  servo_id: number;
  message: string;
};

export type StatusMessage = {
  type: "status";
  uptime_ms: number;
  bus_utilization_percent: number;
  bus_rx_bytes_per_second: number;
  bus_tx_bytes_per_second: number;
  bus_mode?: BusMode;
  servos: ServoTelemetry[];
};

export type DeviceSettings = {
  wifi_mode: "ap" | "sta";
  sta_ssid: string;
  ap_ssid: string;
  ap_subnet: string;
  mdns_hostname: string;
  sta_password_configured: boolean;
  ap_password_configured: boolean;
  idle_timeout_seconds: number;
  idle_timeout_default_seconds: number;
  idle_timeout_saved: boolean;
  servo_baud_rate: number;
  servo_baud_rate_default: number;
  servo_baud_rate_saved: boolean;
  servo_baud_rates: number[];
  servo_telemetry_idle_interval_ms: number;
  servo_telemetry_idle_interval_default_ms: number;
  servo_telemetry_moving_interval_ms: number;
  servo_telemetry_moving_interval_default_ms: number;
  servo_telemetry_intervals_saved: boolean;
} & FirmwareInfo;

export type FirmwareInfo = {
  firmware_version: string;
  firmware_build_id: string;
  firmware_idf_version: string;
  firmware_partition: string;
  firmware_max_size: number;
};

export type NetworkDraft = Omit<DeviceSettings,
  "sta_password_configured" | "ap_password_configured" |
  "idle_timeout_seconds" | "idle_timeout_default_seconds" | "idle_timeout_saved" |
  "servo_baud_rate" | "servo_baud_rate_default" | "servo_baud_rate_saved" | "servo_baud_rates" |
  "servo_telemetry_idle_interval_ms" | "servo_telemetry_idle_interval_default_ms" |
  "servo_telemetry_moving_interval_ms" | "servo_telemetry_moving_interval_default_ms" |
  "servo_telemetry_intervals_saved" | keyof FirmwareInfo> & {
  sta_password: string;
  ap_password: string;
};
