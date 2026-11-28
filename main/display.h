#pragma once

#include <esp_err.h>

namespace display {

esp_err_t init(void);
esp_err_t show_status(const char *status, const char *ssid, const char *address);
esp_err_t set_power_save(bool enabled);

}
