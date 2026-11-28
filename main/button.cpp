#include "button.h"

#include <button_gpio.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <iot_button.h>

#include "board.h"
#include "idle_manager.h"
#include "status_led.h"

namespace button {

/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr char TAG[] = "button";
static constexpr uint16_t LONG_PRESS_MS = 800;
static button_handle_t handle = nullptr;
static TaskHandle_t action_task_handle = nullptr;
static bool activity_led_on = false;

static void action_task(void *)
{
    while (true) {
        uint32_t toggle_count = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (toggle_count > 0) {
            const bool next_state = !activity_led_on;
            const esp_err_t err = status_led::set_activity_led(next_state);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to toggle activity LED: %s", esp_err_to_name(err));
            } else {
                activity_led_on = next_state;
            }
            --toggle_count;
        }
    }
}

static void on_press_down(void *, void *)
{
    idle_manager::notify_activity();
}

static void on_long_press(void *, void *)
{
    idle_manager::notify_activity();
    xTaskNotifyGive(action_task_handle);
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    if (handle || action_task_handle) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xTaskCreate(action_task, "button_action", 2048, nullptr, 3, &action_task_handle) != pdPASS) {
        action_task_handle = nullptr;
        return ESP_ERR_NO_MEM;
    }

    const button_config_t button_config = {};
    button_gpio_config_t gpio_config = {};
    gpio_config.gpio_num = board::BUTTON_PIN;
    gpio_config.active_level = 0;
    esp_err_t err = iot_button_new_gpio_device(&button_config, &gpio_config, &handle);
    if (err == ESP_OK && !handle) {
        err = ESP_FAIL;
    }
    if (err == ESP_OK) {
        err = iot_button_register_cb(handle, BUTTON_PRESS_DOWN, nullptr, on_press_down, nullptr);
    }
    if (err == ESP_OK) {
        button_event_args_t long_press_args = {};
        long_press_args.long_press.press_time = LONG_PRESS_MS;
        err = iot_button_register_cb(handle, BUTTON_LONG_PRESS_START, &long_press_args, on_long_press, nullptr);
    }
    if (err != ESP_OK) {
        if (handle) {
            iot_button_delete(handle);
            handle = nullptr;
        }
        vTaskDelete(action_task_handle);
        action_task_handle = nullptr;
    }
    return err;
}

}