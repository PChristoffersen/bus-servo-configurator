#include "status_led.h"

#include <esp_check.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <led_strip.h>

#include "board.h"

namespace status_led {

static constexpr char TAG[] = "status_led";
static constexpr uint32_t BRIGHTNESS = 16;
static constexpr uint32_t IDLE_BRIGHTNESS = 2;
static constexpr uint32_t WIFI_LED_INDEX = 0;
static constexpr uint32_t MODE_LED_INDEX = 1;
static led_strip_handle_t strip = nullptr;
static SemaphoreHandle_t mutex = nullptr;
static WifiStatus current_wifi_status = WifiStatus::Error;
static bool idle_mode = false;
static ModeLed mode_led = ModeLed::Off;

static esp_err_t update_wifi_led_locked(void)
{
    uint32_t red = 0;
    uint32_t green = 0;
    uint32_t blue = 0;
    switch (current_wifi_status) {
    case WifiStatus::Connecting:
        red = green = idle_mode ? IDLE_BRIGHTNESS : BRIGHTNESS;
        break;
    case WifiStatus::Station:
        green = idle_mode ? IDLE_BRIGHTNESS : BRIGHTNESS;
        break;
    case WifiStatus::AccessPoint:
        blue = idle_mode ? IDLE_BRIGHTNESS : BRIGHTNESS;
        break;
    case WifiStatus::Error:
        red = idle_mode ? IDLE_BRIGHTNESS : BRIGHTNESS;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = led_strip_set_pixel(strip, WIFI_LED_INDEX, red, green, blue);
    if (err == ESP_OK) {
        err = led_strip_refresh(strip);
    }
    return err;
}

static esp_err_t update_mode_led_locked(void)
{
    const uint32_t level = idle_mode ? IDLE_BRIGHTNESS : BRIGHTNESS;
    const uint32_t red = mode_led == ModeLed::Snoop ? level : 0;
    const uint32_t green = mode_led == ModeLed::Passthrough ? level : 0;
    const uint32_t blue = mode_led == ModeLed::Snoop ? level : 0;
    esp_err_t err = led_strip_set_pixel(strip, MODE_LED_INDEX, red, green, blue);
    if (err == ESP_OK) {
        err = led_strip_refresh(strip);
    }
    return err;
}

esp_err_t init(void)
{
    mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_NO_MEM, TAG, "Cannot create LED mutex");

    led_strip_config_t config = {};
    config.strip_gpio_num = board::RGB_LED_PIN;
    config.max_leds = board::RGB_LED_COUNT;
    config.led_model = LED_MODEL_WS2812;
    config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;

    led_strip_rmt_config_t rmt_config = {};
    rmt_config.clk_src = RMT_CLK_SRC_DEFAULT;
    rmt_config.resolution_hz = 10 * 1000 * 1000;

    ESP_RETURN_ON_ERROR(led_strip_new_rmt_device(&config, &rmt_config, &strip), TAG, "LED initialization failed");
    return led_strip_clear(strip);
}

esp_err_t set_wifi_status(WifiStatus status)
{
    if (!strip || !mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    switch (status) {
    case WifiStatus::Connecting:
    case WifiStatus::Station:
    case WifiStatus::AccessPoint:
    case WifiStatus::Error:
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    current_wifi_status = status;
    const esp_err_t err = update_wifi_led_locked();
    xSemaphoreGive(mutex);
    return err;
}

esp_err_t set_idle(bool idle)
{
    if (!strip || !mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    idle_mode = idle;
    esp_err_t err = update_wifi_led_locked();
    if (err == ESP_OK) {
        err = update_mode_led_locked();
    }
    xSemaphoreGive(mutex);
    return err;
}

esp_err_t set_mode_led(ModeLed mode)
{
    if (!strip || !mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    mode_led = mode;
    const esp_err_t err = update_mode_led_locked();
    xSemaphoreGive(mutex);
    return err;
}

}
