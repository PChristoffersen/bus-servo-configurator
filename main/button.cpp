#include "button.h"

#include <button_gpio.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <iot_button.h>

#include "board.h"
#include "bus_mode.h"
#include "idle_manager.h"
#include "wifi.h"

namespace button {

/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr char TAG[] = "button";
static constexpr uint16_t WIFI_SWITCH_PRESS_MS = 2000;
static constexpr uint32_t MODE_CYCLE_CLICKS = 3;
static button_handle_t handle = nullptr;
static TaskHandle_t action_task_handle = nullptr;

enum Action : uint32_t {
    ACTION_WIFI_SWITCH = 1U << 0,
    ACTION_CYCLE_BUS_MODE = 1U << 1,
};

static void action_task(void *)
{
    while (true) {
        uint32_t actions = 0;
        xTaskNotifyWait(0, UINT32_MAX, &actions, portMAX_DELAY);
        if (actions & ACTION_CYCLE_BUS_MODE) {
            const esp_err_t err = bus_mode::cycle_mode();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to change bus mode: %s", esp_err_to_name(err));
            }
        }
        if (actions & ACTION_WIFI_SWITCH) {
            const esp_err_t err = wifi::toggle_mode_and_restart();
            ESP_LOGE(TAG, "Failed to switch Wi-Fi mode: %s", esp_err_to_name(err));
        }
    }
}

static void on_press_down(void *, void *)
{
    idle_manager::notify_activity();
}

static void on_long_press(void *, void *)
{
    xTaskNotify(action_task_handle, ACTION_WIFI_SWITCH, eSetBits);
}

static void on_triple_click(void *, void *)
{
    xTaskNotify(action_task_handle, ACTION_CYCLE_BUS_MODE, eSetBits);
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    if (handle || action_task_handle) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xTaskCreate(action_task, "button_action", 4096, nullptr, 3, &action_task_handle) != pdPASS) {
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
        long_press_args.long_press.press_time = WIFI_SWITCH_PRESS_MS;
        err = iot_button_register_cb(handle, BUTTON_LONG_PRESS_START, &long_press_args,
                                     on_long_press, nullptr);
    }
    if (err == ESP_OK) {
        button_event_args_t click_args = {};
        click_args.multiple_clicks.clicks = MODE_CYCLE_CLICKS;
        err = iot_button_register_cb(handle, BUTTON_MULTIPLE_CLICK, &click_args,
                                     on_triple_click, nullptr);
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