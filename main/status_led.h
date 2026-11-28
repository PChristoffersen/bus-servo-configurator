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
/* Second LED: off in normal mode, blue while servo passthrough is active. */
esp_err_t set_passthrough(bool enabled);

}
