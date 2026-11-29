#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_err.h>
#include <esp_log.h>
#include <esp_ota_ops.h>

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

    // Reaching here means the new firmware started fully; otherwise the bootloader
    // rolls back to the previous image on the next reset.
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
        ESP_LOGI("main", "Firmware update confirmed");
    }

    vTaskDelete(nullptr);
}
