#pragma once

#include <esp_err.h>

namespace console {

esp_err_t init(void);

esp_err_t start(void);
esp_err_t stop(void);

}
