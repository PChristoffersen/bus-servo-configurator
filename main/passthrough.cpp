#include "passthrough.h"

#include <algorithm>
#include <atomic>
#include <inttypes.h>
#include <sdkconfig.h>
#include <esp_check.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "board.h"
#include "console.h"
#include "servo.h"
#include "status_led.h"

namespace passthrough {

/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr char TAG[] = "passthrough";
static SemaphoreHandle_t mutex = nullptr;
static std::atomic<bool> active{false};

static void update_led(bool enabled)
{
    const esp_err_t err = status_led::set_passthrough(enabled);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update passthrough LED: %s", esp_err_to_name(err));
    }
}

static esp_err_t start_locked(void)
{
    if (active) {
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t baud_rate = 0;
    ESP_RETURN_ON_ERROR(servo::claim_passthrough(&baud_rate), TAG, "Cannot claim servo bus");
    ESP_LOGI(TAG, "Starting servo passthrough at %" PRIu32 " baud", baud_rate);

    const uint32_t console_baud = console_baud_rate(baud_rate);
    if (console_baud != baud_rate) {
        ESP_LOGI(TAG, "Console limited to %" PRIu32 " baud", console_baud);
    }
    esp_err_t err = console::enter_passthrough(console_baud);
    if (err == ESP_OK) {
        err = servo::start_passthrough_forwarding(board::PC_UART_PORT);
        if (err != ESP_OK) {
            console::exit_passthrough();
        }
    }
    if (err != ESP_OK) {
        servo::stop_passthrough();
        ESP_LOGE(TAG, "Servo passthrough start failed: %s", esp_err_to_name(err));
        return err;
    }

    active = true;
    update_led(true);
    return ESP_OK;
}

static esp_err_t stop_locked(void)
{
    if (!active) {
        return ESP_ERR_INVALID_STATE;
    }

    // Forwarding must stop before the console UART driver is released.
    esp_err_t err = servo::stop_passthrough();
    if (err != ESP_OK) {
        return err;
    }
    active = false;
    update_led(false);
    err = console::exit_passthrough();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Console restore after passthrough failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Servo passthrough stopped");
    return ESP_OK;
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    ESP_RETURN_ON_FALSE(!mutex, ESP_ERR_INVALID_STATE, TAG, "Passthrough already initialized");
    mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_NO_MEM, TAG, "Cannot create passthrough mutex");
    update_led(false);
    return ESP_OK;
}

esp_err_t start(void)
{
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_INVALID_STATE, TAG, "Passthrough not initialized");
    xSemaphoreTake(mutex, portMAX_DELAY);
    const esp_err_t err = start_locked();
    xSemaphoreGive(mutex);
    return err;
}

esp_err_t stop(void)
{
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_INVALID_STATE, TAG, "Passthrough not initialized");
    xSemaphoreTake(mutex, portMAX_DELAY);
    const esp_err_t err = stop_locked();
    xSemaphoreGive(mutex);
    return err;
}

esp_err_t toggle(void)
{
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_INVALID_STATE, TAG, "Passthrough not initialized");
    xSemaphoreTake(mutex, portMAX_DELAY);
    const esp_err_t err = active ? stop_locked() : start_locked();
    xSemaphoreGive(mutex);
    return err;
}

bool is_active(void)
{
    return active;
}

uint32_t console_baud_rate(uint32_t servo_baud_rate)
{
    return std::min<uint32_t>(servo_baud_rate, CONFIG_PASSTHROUGH_MAX_CONSOLE_BAUD_RATE);
}

}
