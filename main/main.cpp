#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_err.h>
#include <esp_log.h>

#include "board.h"
#include "bus_mode.h"
#include "button.h"
#include "console.h"
#include "display.h"
#include "idle_manager.h"
#include "servo.h"
#include "status_led.h"
#include "wifi.h"
#include "web_server.h"

extern "C" void app_main(void)
{

    ESP_ERROR_CHECK(board::init());
    ESP_ERROR_CHECK(display::init());
    ESP_ERROR_CHECK(status_led::init());
    ESP_ERROR_CHECK(servo::init(bus_mode::saved_mode() != bus_mode::Mode::Normal));
    ESP_ERROR_CHECK(bus_mode::init());
    ESP_ERROR_CHECK(wifi::init());
    ESP_ERROR_CHECK(idle_manager::init());
    ESP_ERROR_CHECK(button::init());
    ESP_ERROR_CHECK(web_server::start());
    ESP_ERROR_CHECK(console::init());

    ESP_ERROR_CHECK(console::start());

    const esp_err_t mode_err = bus_mode::restore_saved_mode();
    if (mode_err != ESP_OK) {
        ESP_LOGE("main", "Failed to restore bus mode: %s", esp_err_to_name(mode_err));
    }

    vTaskDelete(nullptr);
}
