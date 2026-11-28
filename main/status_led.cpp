#include "status_led.h"

#include <esp_check.h>
#include <led_strip.h>

#include "board.h"

namespace status_led {

static constexpr char TAG[] = "status_led";
static constexpr uint32_t BRIGHTNESS = 16;
static constexpr uint32_t WIFI_LED_INDEX = 0;
static led_strip_handle_t strip = nullptr;

esp_err_t init(void)
{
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
    if (!strip) {
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t red = 0;
    uint32_t green = 0;
    uint32_t blue = 0;
    switch (status) {
    case WifiStatus::Connecting:
        red = green = BRIGHTNESS;
        break;
    case WifiStatus::Station:
        green = BRIGHTNESS;
        break;
    case WifiStatus::AccessPoint:
        blue = BRIGHTNESS;
        break;
    case WifiStatus::Error:
        red = BRIGHTNESS;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    ESP_RETURN_ON_ERROR(led_strip_set_pixel(strip, WIFI_LED_INDEX, red, green, blue), TAG, "LED color update failed");
    return led_strip_refresh(strip);
}

}
