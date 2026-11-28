#include "idle_manager.h"

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sdkconfig.h>
#include <esp_console.h>
#include <esp_check.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <nvs.h>

#include "display.h"
#include "status_led.h"

namespace idle_manager {

/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr char TAG[] = "idle_manager";
static constexpr char NVS_NAMESPACE[] = "ui";
static constexpr char IDLE_TIMEOUT_KEY[] = "idle_timeout";
static constexpr uint32_t MAX_IDLE_TIMEOUT_SECONDS = 86400;
static TaskHandle_t task_handle = nullptr;
static QueueHandle_t timeout_queue = nullptr;
static portMUX_TYPE timeout_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t configured_timeout_seconds = CONFIG_UI_IDLE_TIMEOUT_SECONDS;
static bool timeout_saved_in_nvs = false;

static TickType_t timeout_to_ticks(uint32_t seconds)
{
    return pdMS_TO_TICKS(1000U) * seconds;
}

static esp_err_t load_timeout(void)
{
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    uint32_t saved_seconds = 0;
    err = nvs_get_u32(handle, IDLE_TIMEOUT_KEY, &saved_seconds);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK || saved_seconds > MAX_IDLE_TIMEOUT_SECONDS) {
        ESP_LOGW(TAG, "Ignoring invalid saved idle timeout; using configured default");
        return ESP_OK;
    }

    configured_timeout_seconds = saved_seconds;
    timeout_saved_in_nvs = true;
    return ESP_OK;
}

static esp_err_t save_timeout(uint32_t seconds)
{
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_u32(handle, IDLE_TIMEOUT_KEY, seconds);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static esp_err_t clear_timeout(void)
{
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_erase_key(handle, IDLE_TIMEOUT_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static void apply_timeout(uint32_t seconds, bool saved_in_nvs)
{
    portENTER_CRITICAL(&timeout_mux);
    configured_timeout_seconds = seconds;
    timeout_saved_in_nvs = saved_in_nvs;
    portEXIT_CRITICAL(&timeout_mux);
    xQueueOverwrite(timeout_queue, &seconds);
    xTaskNotifyGive(task_handle);
}

static void set_idle_mode(bool idle, bool *is_idle)
{
    if (*is_idle == idle) {
        return;
    }

    const esp_err_t display_err = display::set_power_save(idle);
    if (display_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update display power state: %s", esp_err_to_name(display_err));
    }
    const esp_err_t led_err = status_led::set_idle(idle);
    if (led_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update LED idle state: %s", esp_err_to_name(led_err));
    }
    *is_idle = idle;
}

static void idle_task(void *)
{
    uint32_t timeout_seconds = 0;
    portENTER_CRITICAL(&timeout_mux);
    timeout_seconds = configured_timeout_seconds;
    portEXIT_CRITICAL(&timeout_mux);
    TickType_t last_activity = xTaskGetTickCount();
    bool is_idle = false;

    while (true) {
        const TickType_t now = xTaskGetTickCount();
        const TickType_t idle_timeout_ticks = timeout_to_ticks(timeout_seconds);
        TickType_t wait_ticks = portMAX_DELAY;
        if (idle_timeout_ticks > 0 && !is_idle) {
            const TickType_t elapsed = now - last_activity;
            if (elapsed >= idle_timeout_ticks) {
                set_idle_mode(true, &is_idle);
                continue;
            }
            wait_ticks = idle_timeout_ticks - elapsed;
        }

        if (ulTaskNotifyTake(pdTRUE, wait_ticks) > 0) {
            uint32_t updated_timeout = timeout_seconds;
            if (xQueueReceive(timeout_queue, &updated_timeout, 0) == pdTRUE) {
                timeout_seconds = updated_timeout;
            }
            last_activity = xTaskGetTickCount();
            set_idle_mode(false, &is_idle);
        } else if (idle_timeout_ticks > 0 && !is_idle) {
            set_idle_mode(true, &is_idle);
        }
    }
}

/* --------------------------------------------------------------------------------
 * Commands
 * -------------------------------------------------------------------------------- */

static int idle_timeout_command(int argc, char **argv)
{
    if (argc == 1) {
        uint32_t seconds = 0;
        uint32_t default_seconds = 0;
        bool saved_in_nvs = false;
        get_timeout(&seconds, &saved_in_nvs, &default_seconds);
        printf("Idle timeout: %" PRIu32 " seconds (%s)\n", seconds,
               saved_in_nvs ? "saved in NVS" : "configured default");
        return 0;
    }
    if (argc != 2) {
        printf("Usage: idle_timeout <seconds|default>\n");
        return 1;
    }

    if (strcmp(argv[1], "default") == 0) {
        const esp_err_t err = reset_timeout();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to clear saved idle timeout: %s", esp_err_to_name(err));
            return 1;
        }
        printf("Idle timeout restored to configured default: %d seconds\n", CONFIG_UI_IDLE_TIMEOUT_SECONDS);
        return 0;
    }

    if (argv[1][0] == '\0') {
        printf("Usage: idle_timeout <seconds|default>\n");
        return 1;
    }
    for (const char *digit = argv[1]; *digit; ++digit) {
        if (*digit < '0' || *digit > '9') {
            printf("Idle timeout must be between 0 and %" PRIu32 " seconds\n", MAX_IDLE_TIMEOUT_SECONDS);
            return 1;
        }
    }

    errno = 0;
    char *end = nullptr;
    const unsigned long parsed_seconds = strtoul(argv[1], &end, 10);
    if (errno == ERANGE || *end != '\0' || parsed_seconds > MAX_IDLE_TIMEOUT_SECONDS) {
        printf("Idle timeout must be between 0 and %" PRIu32 " seconds\n", MAX_IDLE_TIMEOUT_SECONDS);
        return 1;
    }

    const uint32_t seconds = static_cast<uint32_t>(parsed_seconds);
    const esp_err_t err = set_timeout(seconds);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save idle timeout: %s", esp_err_to_name(err));
        return 1;
    }
    printf("Idle timeout saved: %" PRIu32 " seconds%s\n", seconds,
           seconds == 0 ? " (disabled)" : "");
    return 0;
}

static esp_err_t register_commands(void)
{
    constexpr esp_console_cmd_t timeout_cmd = {
        .command = "idle_timeout",
        .help = "Get or set the idle timeout in seconds; use 'default' to restore the configured default",
        .hint = "<seconds|default>",
        .func = &idle_timeout_command,
        .argtable = nullptr,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    return esp_console_cmd_register(&timeout_cmd);
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    if (task_handle) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_RETURN_ON_ERROR(load_timeout(), TAG, "Failed to load idle timeout");
    timeout_queue = xQueueCreate(1, sizeof(uint32_t));
    ESP_RETURN_ON_FALSE(timeout_queue, ESP_ERR_NO_MEM, TAG, "Cannot create idle timeout queue");

    if (xTaskCreate(idle_task, "idle_manager", 3072, nullptr, 3, &task_handle) != pdPASS) {
        task_handle = nullptr;
        vQueueDelete(timeout_queue);
        timeout_queue = nullptr;
        return ESP_ERR_NO_MEM;
    }

    const esp_err_t err = register_commands();
    if (err != ESP_OK) {
        vTaskDelete(task_handle);
        task_handle = nullptr;
        vQueueDelete(timeout_queue);
        timeout_queue = nullptr;
        return err;
    }
    return ESP_OK;
}

void notify_activity(void)
{
    if (task_handle) {
        xTaskNotifyGive(task_handle);
    }
}

esp_err_t get_timeout(uint32_t *seconds, bool *saved_in_nvs, uint32_t *default_seconds)
{
    if (!seconds || !saved_in_nvs || !default_seconds) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&timeout_mux);
    *seconds = configured_timeout_seconds;
    *saved_in_nvs = timeout_saved_in_nvs;
    *default_seconds = CONFIG_UI_IDLE_TIMEOUT_SECONDS;
    portEXIT_CRITICAL(&timeout_mux);
    return ESP_OK;
}

esp_err_t set_timeout(uint32_t seconds)
{
    if (seconds > MAX_IDLE_TIMEOUT_SECONDS) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!task_handle || !timeout_queue) {
        return ESP_ERR_INVALID_STATE;
    }

    const esp_err_t err = save_timeout(seconds);
    if (err != ESP_OK) {
        return err;
    }
    apply_timeout(seconds, true);
    return ESP_OK;
}

esp_err_t reset_timeout(void)
{
    if (!task_handle || !timeout_queue) {
        return ESP_ERR_INVALID_STATE;
    }

    const esp_err_t err = clear_timeout();
    if (err != ESP_OK) {
        return err;
    }
    apply_timeout(CONFIG_UI_IDLE_TIMEOUT_SECONDS, false);
    return ESP_OK;
}

}