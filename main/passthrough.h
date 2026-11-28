#pragma once

#include <esp_err.h>
#include <stdint.h>

namespace passthrough {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void);
/* Forward raw traffic between the console UART and the servo bus. */
esp_err_t start(void);
/* Return the servo bus and console UART to normal operation. */
esp_err_t stop(void);
esp_err_t toggle(void);
bool is_active(void);
/* Console UART baud rate used in passthrough for the given servo bus rate. */
uint32_t console_baud_rate(uint32_t servo_baud_rate);

}
