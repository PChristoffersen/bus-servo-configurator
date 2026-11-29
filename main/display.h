#pragma once

#include <esp_err.h>

namespace display {

esp_err_t init(void);
/* In access point mode the SSID is what clients need to find the device, so
 * the IP is dropped when both do not fit on one line. */
esp_err_t show_status(const char *status, const char *ssid, const char *address,
                      bool access_point = false);
esp_err_t set_power_save(bool enabled);
/* Large mode label on the top half of the screen; empty to hide. */
esp_err_t show_mode(const char *mode);

}
