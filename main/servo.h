#pragma once

#include <esp_err.h>
#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace servo {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

constexpr uint8_t MIN_ID { 0 };
constexpr uint8_t MAX_ID { 253 };
inline constexpr uint32_t BAUD_RATES[] {
    1000000, 500000, 250000, 128000, 115200, 76800,
    57600, 38400, 19200, 14400, 9600, 4800
};

struct ScanResult {
    uint8_t id;
    uint8_t model_l;
    uint8_t model_h;
    bool model_valid;
};

/* Initialize the servo UART and attach the protocol driver. */
esp_err_t init(void);
esp_err_t scan(std::vector<ScanResult> &results, uint8_t first_id = MIN_ID, uint8_t last_id = MAX_ID);
esp_err_t get_baud_rate(uint32_t *baud_rate, bool *saved_in_nvs, uint32_t *default_baud_rate);
esp_err_t set_baud_rate(uint32_t baud_rate);
esp_err_t reset_baud_rate(void);

}
