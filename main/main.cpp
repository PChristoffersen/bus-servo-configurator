#include <stdio.h>
#include <inttypes.h>
#include <vector>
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
#include "servo.h"
#include "status_led.h"
#include "wifi.h"
#include "web_server.h"

extern "C" void app_main(void)
{

    ESP_ERROR_CHECK(board::init());
    ESP_ERROR_CHECK(display::init());
    ESP_ERROR_CHECK(status_led::init());
    ESP_ERROR_CHECK(servo::init());
    ESP_ERROR_CHECK(wifi::init());
    ESP_ERROR_CHECK(idle_manager::init());
    ESP_ERROR_CHECK(button::init());
    ESP_ERROR_CHECK(web_server::start());
    ESP_ERROR_CHECK(console::init());

    vTaskDelay(pdMS_TO_TICKS(4000));

    std::vector<servo::ScanResult> servos;
    esp_err_t scan_err = servo::scan(servos);
    if (scan_err != ESP_OK) {
        printf("Servo bus scan failed: %s\n", esp_err_to_name(scan_err));
    } else if (servos.empty()) {
        printf("Servo bus scan found no servos\n");
    } else {
        printf("Servo bus scan found %zu servo(s):\n", servos.size());
        for (const auto &servo : servos) {
            if (servo.model_valid) {
                printf("  ID %u, model %u.%u\n", servo.id, servo.model_h, servo.model_l);
            } else {
                printf("  ID %u, model unavailable\n", servo.id);
            }
        }
    }
    fflush(stdout);

    ESP_ERROR_CHECK(console::start());

    vTaskDelete(nullptr);
}
