#pragma once

#include <esp_err.h>
#include <stdint.h>

namespace bus_mode {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

enum class Mode : uint8_t {
    Normal = 0,      // The controller polls and commands the servo bus
    Passthrough = 1, // Raw traffic is forwarded between the console UART and the bus
    Snoop = 2,       // Receive only: another controller owns the bus
};

esp_err_t init(void);
/* Mode saved before the last restart. Readable before init(); used to keep the
 * servo bus silent during boot when restarting into passthrough or snoop. */
Mode saved_mode(void);
/* Re-enter the mode saved before the last restart. Call after the console REPL
 * has been started. */
esp_err_t restore_saved_mode(void);
esp_err_t set_mode(Mode mode);
Mode get_mode(void);
/* Long-press action: enter passthrough from normal mode, otherwise return to normal. */
esp_err_t toggle_passthrough(void);

const char *mode_name(Mode mode);
bool parse_mode(const char *name, Mode *mode);
/* Console UART baud rate used in passthrough for the given servo bus rate. */
uint32_t console_baud_rate(uint32_t servo_baud_rate);

}
