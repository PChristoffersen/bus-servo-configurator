#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_system.h>

#include "board.h"
#include "console.h"
#include "wifi.h"

extern "C" void app_main(void)
{

    board::init();
    wifi::init();
    console::init();

    vTaskDelay(pdMS_TO_TICKS(2000));

    console::start();

    vTaskDelete(nullptr);
}
