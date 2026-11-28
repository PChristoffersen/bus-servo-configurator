#include "board.h"

#include <esp_log.h>
#include <nvs.h>
#include <nvs_flash.h>

namespace board {

static constexpr char TAG[] = "board";


/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */
static esp_err_t init_nvs()
{
    ESP_LOGI(TAG, "NVS init");
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGI(TAG, "Erasing NVS flash");
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            return err;
        }
        err = nvs_flash_init();
    }
    return err;
}



 /* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    return init_nvs();
}

}