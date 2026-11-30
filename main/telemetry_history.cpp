#include "telemetry_history.h"

#include <string.h>
#include <algorithm>
#include <sdkconfig.h>
#include <esp_check.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace telemetry_history {

/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr char TAG[] = "history";
static constexpr size_t BUDGET_BYTES = CONFIG_SERVO_HISTORY_BUDGET_KB * 1024;
static constexpr size_t VALUES_PER_SERVO = 4;
static constexpr uint8_t FORMAT_VERSION = 2;

// Statically allocated so the history never competes for heap at runtime.
static uint8_t buffer[BUDGET_BYTES];
static SemaphoreHandle_t mutex = nullptr;
static uint8_t ids[MAX_SERVOS] = {};
static size_t servo_count = 0;
static size_t row_size = 0;
static size_t capacity = 0;  // Rows that fit in the buffer
static size_t head = 0;      // Next row to write
static size_t rows = 0;

static void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = static_cast<uint8_t>(value);
    out[1] = static_cast<uint8_t>(value >> 8);
}

static void put_u32(uint8_t *out, uint32_t value)
{
    put_u16(out, static_cast<uint16_t>(value));
    put_u16(out + 2, static_cast<uint16_t>(value >> 16));
}

static void reset_locked(const Sample *samples, size_t count)
{
    servo_count = count;
    for (size_t i = 0; i < count; i++) {
        ids[i] = samples[i].id;
    }
    row_size = sizeof(uint32_t) + count * VALUES_PER_SERVO * sizeof(int16_t);
    capacity = BUDGET_BYTES / row_size;
    head = 0;
    rows = 0;
}

static bool same_servos_locked(const Sample *samples, size_t count)
{
    if (count != servo_count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (ids[i] != samples[i].id) {
            return false;
        }
    }
    return true;
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    ESP_RETURN_ON_FALSE(!mutex, ESP_ERR_INVALID_STATE, TAG, "History already initialized");
    mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_NO_MEM, TAG, "Cannot create history mutex");
    return ESP_OK;
}

void record(uint32_t time_ms, const Sample *samples, size_t count)
{
    if (!mutex || count == 0 || count > MAX_SERVOS) {
        return;
    }
    // A client reading the history must not stall servo polling.
    if (xSemaphoreTake(mutex, 0) != pdTRUE) {
        return;
    }
    if (!same_servos_locked(samples, count)) {
        reset_locked(samples, count);
    }
    uint8_t *row = buffer + head * row_size;
    put_u32(row, time_ms);
    uint8_t *value = row + sizeof(uint32_t);
    for (size_t i = 0; i < count; i++) {
        put_u16(value, static_cast<uint16_t>(samples[i].position));
        put_u16(value + 2, static_cast<uint16_t>(samples[i].load));
        put_u16(value + 4, static_cast<uint16_t>(samples[i].current));
        put_u16(value + 6, static_cast<uint16_t>(samples[i].temperature));
        value += VALUES_PER_SERVO * sizeof(int16_t);
    }
    head = (head + 1) % capacity;
    if (rows < capacity) {
        rows++;
    }
    xSemaphoreGive(mutex);
}

esp_err_t stream(uint32_t now_ms, Writer write, void *context)
{
    ESP_RETURN_ON_FALSE(mutex && write, ESP_ERR_INVALID_STATE, TAG, "History not initialized");
    xSemaphoreTake(mutex, portMAX_DELAY);

    uint8_t header[10 + MAX_SERVOS] = {};
    header[0] = FORMAT_VERSION;
    header[1] = static_cast<uint8_t>(servo_count);
    put_u16(header + 2, SAMPLE_INTERVAL_MS);
    put_u16(header + 4, static_cast<uint16_t>(rows));
    put_u32(header + 6, now_ms);
    memcpy(header + 10, ids, servo_count);
    esp_err_t err = write(context, header, 10 + servo_count);

    // The ring holds at most two contiguous runs: oldest..end, then start..head.
    const size_t oldest = (head + capacity - rows) % capacity;
    const size_t first_run = std::min(rows, capacity - oldest);
    if (err == ESP_OK && first_run > 0) {
        err = write(context, buffer + oldest * row_size, first_run * row_size);
    }
    if (err == ESP_OK && rows > first_run) {
        err = write(context, buffer, (rows - first_run) * row_size);
    }
    xSemaphoreGive(mutex);
    return err;
}

}
