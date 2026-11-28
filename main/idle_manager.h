#pragma once

#include <esp_err.h>
#include <stdint.h>

namespace idle_manager {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void);
void notify_activity(void);
esp_err_t get_timeout(uint32_t *seconds, bool *saved_in_nvs, uint32_t *default_seconds);
esp_err_t set_timeout(uint32_t seconds);
esp_err_t reset_timeout(void);

}