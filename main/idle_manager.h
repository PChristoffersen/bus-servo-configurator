#pragma once

#include <esp_err.h>

namespace idle_manager {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void);
void notify_activity(void);

}