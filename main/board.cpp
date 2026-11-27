#include "board.h"

#include <esp_log.h>
#include <esp_check.h>
#include <nvs.h>
#include <nvs_flash.h>

namespace board {

static constexpr char TAG[] = "board";


/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */
static void init_nvs()
{
    esp_err_t ret;

    ESP_LOGI(TAG, "NVS init");
    ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGI(TAG, "Erasing NVS flash");
        ESP_ERROR_CHECK( nvs_flash_erase() );
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}


 /* --------------------------------------------------------------------------------
 * Commands
 * -------------------------------------------------------------------------------- */


 /* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

void init(void) 
{
    init_nvs();
}

}