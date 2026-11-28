#include "servo.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <driver/uart.h>
#include <esp_check.h>
#include <esp_console.h>
#include <esp_log.h>
#include <nvs.h>
#include <SCServo.h>

#include "board.h"

namespace servo {

static constexpr char TAG[] = "servo";
static constexpr char NVS_NAMESPACE[] = "servo";
static constexpr char BAUD_RATE_KEY[] = "baud_rate";

static SMS_STS bus;
static SemaphoreHandle_t bus_mutex = nullptr;
static uint32_t configured_baud_rate = CONFIG_SERVO_BAUD_RATE;
static bool baud_rate_saved_in_nvs = false;

 /* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static bool is_supported_baud_rate(uint32_t baud_rate)
{
    for (uint32_t supported_rate : BAUD_RATES) {
        if (supported_rate == baud_rate) {
            return true;
        }
    }
    return false;
}

static esp_err_t load_baud_rate(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    uint32_t saved_baud_rate = 0;
    err = nvs_get_u32(handle, BAUD_RATE_KEY, &saved_baud_rate);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Ignoring invalid saved servo baud rate: %s", esp_err_to_name(err));
        return ESP_OK;
    }
    if (!is_supported_baud_rate(saved_baud_rate)) {
        ESP_LOGW(TAG, "Ignoring unsupported saved servo baud rate: %" PRIu32, saved_baud_rate);
        return ESP_OK;
    }

    configured_baud_rate = saved_baud_rate;
    baud_rate_saved_in_nvs = true;
    return ESP_OK;
}

static esp_err_t save_baud_rate(uint32_t baud_rate)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_u32(handle, BAUD_RATE_KEY, baud_rate);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static esp_err_t clear_saved_baud_rate(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_erase_key(handle, BAUD_RATE_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

 /* --------------------------------------------------------------------------------
 * Commands
 * -------------------------------------------------------------------------------- */

static bool parse_servo_id(const char *str, uint8_t *id)
{
    char *end = nullptr;
    long value = strtol(str, &end, 0);
    if (end == str || *end != '\0' || value < MIN_ID || value > MAX_ID) {
        return false;
    }
    *id = static_cast<uint8_t>(value);
    return true;
}

static int servo_scan_command(int argc, char **argv)
{
    uint8_t first_id = MIN_ID;
    uint8_t last_id = MAX_ID;
    if (argc > 3
        || (argc >= 2 && !parse_servo_id(argv[1], &first_id))
        || (argc == 3 && !parse_servo_id(argv[2], &last_id))
        || first_id > last_id) {
        printf("Usage: servo_scan [first_id [last_id]] (IDs %u-%u)\n", MIN_ID, MAX_ID);
        return 1;
    }

    printf("Scanning servo IDs %u-%u...\n", first_id, last_id);
    std::vector<ScanResult> results;
    esp_err_t err = scan(results, first_id, last_id);
    if (err != ESP_OK) {
        printf("Scan failed: %s\n", esp_err_to_name(err));
        return 1;
    }

    if (results.empty()) {
        printf("No servos found\n");
        return 0;
    }
    printf(" ID  Model\n");
    for (const auto &result : results) {
        if (result.model_valid) {
            printf("%3u  %u.%u\n", result.id, result.model_h, result.model_l);
        } else {
            printf("%3u  ?\n", result.id);
        }
    }
    printf("Found %u servo(s)\n", static_cast<unsigned>(results.size()));
    return 0;
}

static int servo_baud_command(int argc, char **argv)
{
    if (argc > 2) {
        printf("Usage: servo_baud [baud_rate|default]\n");
        return 1;
    }

    if (argc == 1) {
        uint32_t baud_rate;
        uint32_t default_baud_rate;
        bool saved_in_nvs;
        esp_err_t err = get_baud_rate(&baud_rate, &saved_in_nvs, &default_baud_rate);
        if (err != ESP_OK) {
            printf("Unable to read servo baud rate: %s\n", esp_err_to_name(err));
            return 1;
        }
        printf("Servo baud rate: %" PRIu32 " (default: %" PRIu32 ", %s)\n",
               baud_rate, default_baud_rate, saved_in_nvs ? "saved in NVS" : "using default");
        return 0;
    }

    const bool use_default = strcmp(argv[1], "default") == 0;
    esp_err_t err;
    if (use_default) {
        err = reset_baud_rate();
    } else {
        char *end = nullptr;
        errno = 0;
        const unsigned long baud_rate = strtoul(argv[1], &end, 10);
        if (errno == ERANGE || end == argv[1] || *end != '\0' || baud_rate > UINT32_MAX) {
            printf("Invalid baud rate. Usage: servo_baud [baud_rate|default]\n");
            return 1;
        }
        err = set_baud_rate(static_cast<uint32_t>(baud_rate));
    }

    if (err == ESP_ERR_INVALID_ARG) {
        printf("Unsupported servo baud rate. Supported rates:");
        for (uint32_t baud_rate : BAUD_RATES) {
            printf(" %" PRIu32, baud_rate);
        }
        printf("\n");
        return 1;
    }
    if (err != ESP_OK) {
        printf("Unable to update servo baud rate: %s\n", esp_err_to_name(err));
        return 1;
    }

    printf(use_default ? "Servo baud rate restored to default and applied immediately\n"
                       : "Servo baud rate updated and applied immediately\n");
    return 0;
}

static esp_err_t register_commands(void)
{
    constexpr esp_console_cmd_t scan_cmd = {
        .command = "servo_scan",
        .help = "Ping servo IDs on the bus and list responding servos",
        .hint = "[first_id [last_id]]",
        .func = &servo_scan_command,
        .argtable = nullptr,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&scan_cmd), TAG, "Failed to register servo_scan command");

    constexpr esp_console_cmd_t baud_cmd = {
        .command = "servo_baud",
        .help = "Get or set the servo bus baud rate; use 'default' to restore the default",
        .hint = "[baud_rate|default]",
        .func = &servo_baud_command,
        .argtable = nullptr,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&baud_cmd), TAG, "Failed to register servo_baud command");
    return ESP_OK;
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    ESP_RETURN_ON_FALSE(is_supported_baud_rate(CONFIG_SERVO_BAUD_RATE), ESP_ERR_INVALID_ARG,
                        TAG, "Configured default servo baud rate is unsupported");
    configured_baud_rate = CONFIG_SERVO_BAUD_RATE;
    baud_rate_saved_in_nvs = false;
    ESP_RETURN_ON_ERROR(load_baud_rate(), TAG, "Failed to load servo baud rate");

    ESP_LOGI(TAG, "Servo UART init (UART%d, %d baud, tx=%d, rx=%d)",
             board::SERVO_UART_PORT, configured_baud_rate, board::SERVO_TX_PIN, board::SERVO_RX_PIN);

    if (!uart_is_driver_installed(board::SERVO_UART_PORT)) {
        ESP_RETURN_ON_ERROR(uart_driver_install(board::SERVO_UART_PORT, 256, 256, 0, nullptr, 0),
                            TAG, "Servo UART driver install failed");
    }

    uart_config_t config = {};
    config.baud_rate = configured_baud_rate;
    config.data_bits = UART_DATA_8_BITS;
    config.parity = UART_PARITY_DISABLE;
    config.stop_bits = UART_STOP_BITS_1;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;

    ESP_RETURN_ON_ERROR(uart_param_config(board::SERVO_UART_PORT, &config),
                        TAG, "Servo UART configuration failed");
    ESP_RETURN_ON_ERROR(uart_set_pin(board::SERVO_UART_PORT, board::SERVO_TX_PIN, board::SERVO_RX_PIN,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE),
                        TAG, "Servo UART pin configuration failed");

    bus_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_NO_MEM, TAG, "Failed to create bus mutex");

    bus.attach(board::SERVO_UART_PORT);
    return register_commands();
}

esp_err_t get_baud_rate(uint32_t *baud_rate, bool *saved_in_nvs, uint32_t *default_baud_rate)
{
    if (!baud_rate || !saved_in_nvs || !default_baud_rate) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bus_mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    *baud_rate = configured_baud_rate;
    *saved_in_nvs = baud_rate_saved_in_nvs;
    *default_baud_rate = CONFIG_SERVO_BAUD_RATE;
    xSemaphoreGive(bus_mutex);
    return ESP_OK;
}

esp_err_t set_baud_rate(uint32_t baud_rate)
{
    if (!is_supported_baud_rate(baud_rate)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bus_mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const uint32_t old_baud_rate = configured_baud_rate;
    esp_err_t err = uart_set_baudrate(board::SERVO_UART_PORT, baud_rate);
    if (err == ESP_OK) {
        err = save_baud_rate(baud_rate);
        if (err != ESP_OK) {
            const esp_err_t restore_err = uart_set_baudrate(board::SERVO_UART_PORT, old_baud_rate);
            if (restore_err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to restore servo UART baud rate: %s", esp_err_to_name(restore_err));
            }
        }
    }
    if (err == ESP_OK) {
        configured_baud_rate = baud_rate;
        baud_rate_saved_in_nvs = true;
    }
    xSemaphoreGive(bus_mutex);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "Servo baud rate set to %" PRIu32, baud_rate);
    return ESP_OK;
}

esp_err_t reset_baud_rate(void)
{
    if (!bus_mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const uint32_t old_baud_rate = configured_baud_rate;
    esp_err_t err = uart_set_baudrate(board::SERVO_UART_PORT, CONFIG_SERVO_BAUD_RATE);
    if (err == ESP_OK) {
        err = clear_saved_baud_rate();
        if (err != ESP_OK) {
            const esp_err_t restore_err = uart_set_baudrate(board::SERVO_UART_PORT, old_baud_rate);
            if (restore_err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to restore servo UART baud rate: %s", esp_err_to_name(restore_err));
            }
        }
    }
    if (err == ESP_OK) {
        configured_baud_rate = CONFIG_SERVO_BAUD_RATE;
        baud_rate_saved_in_nvs = false;
    }
    xSemaphoreGive(bus_mutex);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "Servo baud rate restored to configured default (%d)", CONFIG_SERVO_BAUD_RATE);
    return ESP_OK;
}


esp_err_t scan(std::vector<ScanResult> &results, uint8_t first_id, uint8_t last_id)
{
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");
    ESP_RETURN_ON_FALSE(first_id <= last_id && last_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG, "Invalid ID range");

    results.clear();

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    for (int id = first_id; id <= last_id; id++) {
        if (bus.Ping(id) != id) {
            continue;
        }

        ScanResult result = {
            .id = static_cast<uint8_t>(id),
            .model_l = 0,
            .model_h = 0,
            .model_valid = false,
        };
        uint8_t model[2];
        if (bus.Read(id, SMS_STS_MODEL_L, model, sizeof(model)) == sizeof(model)) {
            result.model_l = model[0];
            result.model_h = model[1];
            result.model_valid = true;
        }
        ESP_LOGD(TAG, "Found servo %d", id);
        results.push_back(result);
    }
    xSemaphoreGive(bus_mutex);

    ESP_LOGI(TAG, "Scan of IDs %u-%u found %u servo(s)", first_id, last_id, static_cast<unsigned>(results.size()));
    return ESP_OK;
}

}
