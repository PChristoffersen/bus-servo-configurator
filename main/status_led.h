#pragma once

#include <esp_err.h>

namespace status_led {

enum class WifiStatus {
    Connecting,
    Station,
    AccessPoint,
    Error,
};

esp_err_t init(void);
esp_err_t set_wifi_status(WifiStatus status);
esp_err_t set_idle(bool idle);
enum class ModeLed {
    Off,
    Passthrough,  // Green
    Snoop,        // Magenta
};

/* Second LED shows the servo bus mode. */
esp_err_t set_mode_led(ModeLed mode);

}
