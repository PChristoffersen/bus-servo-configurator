#pragma once

#include <esp_err.h>
#include <stddef.h>
#include <stdint.h>
#include <sdkconfig.h>

namespace telemetry_history {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

inline constexpr int16_t MISSING = INT16_MIN;  // Value not available for this sample
inline constexpr uint32_t SAMPLE_INTERVAL_MS = CONFIG_SERVO_HISTORY_INTERVAL_MS;
inline constexpr size_t MAX_SERVOS = CONFIG_SERVO_MAX_SERVOS;

struct Sample {
    uint8_t id;
    int16_t position;
    int16_t load;
    int16_t current;
    int16_t temperature;
};

esp_err_t init(void);
/* Append one row. The history restarts when the set of servo IDs changes. Never
 * blocks: the sample is skipped while the history is being read. */
void record(uint32_t time_ms, const Sample *samples, size_t count);

/* Stream the history in the binary format below. `write` is called with
 * consecutive chunks and stops the stream by returning an error.
 *
 *   u8  version (2)        u8  servo count (n)      u16 sample interval ms
 *   u16 row count          u32 board uptime ms when sent
 *   u8  ids[n]
 *   rows, oldest first:    u32 uptime ms, then per servo i16 position, i16 load,
 *                          i16 current, i16 temperature (INT16_MIN when missing)
 * All values are little-endian. */
using Writer = esp_err_t (*)(void *context, const uint8_t *data, size_t length);
esp_err_t stream(uint32_t now_ms, Writer write, void *context);

}
