export type ConnectionState = "Connecting" | "Online" | "Offline" | "Invalid response";
export type DeviceView = "status" | "settings";

export type StatusMessage = {
  type: "status";
  uptime_ms: number;
  free_heap_bytes: number;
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
};

export type NetworkDraft = Omit<DeviceSettings,
  "sta_password_configured" | "ap_password_configured" |
  "idle_timeout_seconds" | "idle_timeout_default_seconds" | "idle_timeout_saved" |
  "servo_baud_rate" | "servo_baud_rate_default" | "servo_baud_rate_saved" | "servo_baud_rates"> & {
  sta_password: string;
  ap_password: string;
};
