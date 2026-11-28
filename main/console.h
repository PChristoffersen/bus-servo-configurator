#pragma once

#include <esp_err.h>

namespace console {

esp_err_t init(void);

esp_err_t start(void);
esp_err_t stop(void);

/* Stop the REPL, silence all console output, flush the console UART and
 * reconfigure it for raw traffic at baud_rate. */
esp_err_t enter_passthrough(uint32_t baud_rate);
/* Release the console UART, restore logging and restart the REPL. */
esp_err_t exit_passthrough(void);

}
