#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_system.h>
#include <esp_err.h>

#include "board.h"
#include "button.h"
#include "console.h"
#include "display.h"
#include "idle_manager.h"
#include "status_led.h"
#include "wifi.h"
#include "web_server.h"

extern "C" void app_main(void)
{

    ESP_ERROR_CHECK(board::init());
    ESP_ERROR_CHECK(display::init());
    ESP_ERROR_CHECK(status_led::init());
    ESP_ERROR_CHECK(wifi::init());
    ESP_ERROR_CHECK(idle_manager::init());
    ESP_ERROR_CHECK(button::init());
    ESP_ERROR_CHECK(web_server::start());
    ESP_ERROR_CHECK(console::init());

    vTaskDelay(pdMS_TO_TICKS(4000));

    ESP_ERROR_CHECK(console::start());

    vTaskDelete(nullptr);
}
