#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_system.h>
#include <esp_err.h>

#include "board.h"
#include "console.h"
#include "display.h"
#include "status_led.h"
#include "wifi.h"

extern "C" void app_main(void)
{

    board::init();
    ESP_ERROR_CHECK(display::init());
    ESP_ERROR_CHECK(status_led::init());
    wifi::init();
    console::init();

    vTaskDelay(pdMS_TO_TICKS(2000));

    console::start();

    vTaskDelete(nullptr);
}
