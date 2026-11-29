#include "display.h"

#include <cstdio>
#include <cstring>

#include <driver/i2c_master.h>
#include <esp_check.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <u8g2.h>

#include "board.h"

namespace display {

static constexpr char TAG[] = "display";
static constexpr uint8_t ADDRESS = 0x3c;
static constexpr int TIMEOUT_MS = 1000;

static i2c_master_bus_handle_t bus = nullptr;
static i2c_master_dev_handle_t device = nullptr;
static SemaphoreHandle_t mutex = nullptr;
static u8g2_t screen;
static esp_err_t transfer_error = ESP_OK;
static char current_status[64] = {};
static char current_ssid[33] = {};
static char current_address[16] = {};
static char current_mode[16] = {};
static bool current_access_point = false;
static bool power_save_enabled = false;

 /* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr int WIDTH = 128;
static constexpr int SMALL_CHAR_WIDTH = 6;  // u8g2_font_6x10_tf is monospaced

static void draw_mode_locked(void)
{
    if (current_mode[0] == '\0') {
        return;
    }
    u8g2_SetFont(&screen, u8g2_font_helvB12_tr);
    if (u8g2_GetStrWidth(&screen, current_mode) > WIDTH) {
        u8g2_SetFont(&screen, u8g2_font_helvB10_tr);
    }
    u8g2_DrawStr(&screen, 0, 12, current_mode);
}

static void draw_truncated_locked(int x, int y, const char *text, int max_chars)
{
    if (max_chars <= 0 || text[0] == '\0') {
        return;
    }
    char line[sizeof(current_ssid)] = {};
    if (static_cast<int>(strlen(text)) <= max_chars) {
        snprintf(line, sizeof(line), "%s", text);
    } else {
        snprintf(line, sizeof(line), "%.*s~", max_chars - 1, text);
    }
    u8g2_DrawStr(&screen, x, y, line);
}

static void draw_network_line_locked(int y)
{
    // SSID on the left, IP right-aligned.
    constexpr int line_chars = WIDTH / SMALL_CHAR_WIDTH;
    const char *address = current_address[0] != '\0' ? current_address : "no IP";
    const int address_chars = static_cast<int>(strlen(address));
    const int ssid_chars = static_cast<int>(strlen(current_ssid));
    const bool both_fit = ssid_chars + 1 + address_chars <= line_chars;

    if (current_access_point && !both_fit) {
        draw_truncated_locked(0, y, current_ssid, line_chars);
        return;
    }
    // In station mode the IP is needed to reach the web UI; shorten the SSID instead.
    u8g2_DrawStr(&screen, WIDTH - address_chars * SMALL_CHAR_WIDTH, y, address);
    draw_truncated_locked(0, y, current_ssid, line_chars - address_chars - 1);
}

static esp_err_t draw_status_locked(void)
{
    transfer_error = ESP_OK;
    u8g2_ClearBuffer(&screen);
    draw_mode_locked();
    u8g2_SetFont(&screen, u8g2_font_6x10_tf);
    // 7 px capitals with 2 px descenders: two lines fit below the mode label.
    u8g2_DrawStr(&screen, 0, 21, current_status);
    draw_network_line_locked(30);
    u8g2_SendBuffer(&screen);
    return transfer_error;
}

static uint8_t i2c_callback(u8x8_t *, uint8_t message, uint8_t length, void *data)
{
    static uint8_t buffer[132];
    static size_t used = 0;

    switch (message) {
    case U8X8_MSG_BYTE_INIT:
    case U8X8_MSG_BYTE_SET_DC:
        return 1;
    case U8X8_MSG_BYTE_START_TRANSFER:
        used = 0;
        return 1;
    case U8X8_MSG_BYTE_SEND:
        if (length > sizeof(buffer) - used) {
            transfer_error = ESP_ERR_INVALID_SIZE;
            return 0;
        }
        memcpy(buffer + used, data, length);
        used += length;
        return 1;
    case U8X8_MSG_BYTE_END_TRANSFER:
        if (transfer_error == ESP_OK) {
            transfer_error = i2c_master_transmit(device, buffer, used, TIMEOUT_MS);
        }
        return transfer_error == ESP_OK;
    default:
        return 0;
    }
}

static uint8_t delay_callback(u8x8_t *, uint8_t message, uint8_t value, void *)
{
    switch (message) {
    case U8X8_MSG_GPIO_AND_DELAY_INIT:
    case U8X8_MSG_GPIO_RESET:
        return 1;
    case U8X8_MSG_DELAY_MILLI:
        vTaskDelay(pdMS_TO_TICKS(value) ? pdMS_TO_TICKS(value) : 1);
        return 1;
    case U8X8_MSG_DELAY_10MICRO:
        esp_rom_delay_us(value * 10);
        return 1;
    case U8X8_MSG_DELAY_100NANO:
        esp_rom_delay_us(1);
        return 1;
    case U8X8_MSG_DELAY_I2C:
        if (value != 0) {
            esp_rom_delay_us(5 / value);
        }
        return 1;
    default:
        return 0;
    }
}

esp_err_t init(void)
{
    mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_NO_MEM, TAG, "Cannot create display mutex");

    i2c_master_bus_config_t bus_config = {};
    bus_config.i2c_port = board::I2C_PORT;
    bus_config.sda_io_num = board::I2C_SDA_PIN;
    bus_config.scl_io_num = board::I2C_SCL_PIN;
    bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_config.glitch_ignore_cnt = 7;
    bus_config.flags.enable_internal_pullup = true;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &bus), TAG, "I2C bus initialization failed");
    ESP_RETURN_ON_ERROR(i2c_master_probe(bus, ADDRESS, TIMEOUT_MS), TAG, "Display not detected at 0x%02x", ADDRESS);

    i2c_device_config_t device_config = {};
    device_config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    device_config.device_address = ADDRESS;
    device_config.scl_speed_hz = 400000;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device_config, &device), TAG, "Display device setup failed");

    u8g2_Setup_ssd1306_i2c_128x32_univision_f(&screen, U8G2_R0, i2c_callback, delay_callback);
    u8g2_SetI2CAddress(&screen, ADDRESS << 1);
    transfer_error = ESP_OK;
    u8g2_InitDisplay(&screen);
    u8g2_SetPowerSave(&screen, 0);
    ESP_RETURN_ON_ERROR(transfer_error, TAG, "Display initialization failed");
    return show_status("Starting...", "", "");
}

esp_err_t show_status(const char *status, const char *ssid, const char *address,
                      bool access_point)
{
    if (!status || !ssid || !address) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!mutex || !device) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    snprintf(current_status, sizeof(current_status), "%s", status);
    snprintf(current_ssid, sizeof(current_ssid), "%s", ssid);
    snprintf(current_address, sizeof(current_address), "%s", address);
    current_access_point = access_point;
    const esp_err_t result = power_save_enabled ? ESP_OK : draw_status_locked();
    xSemaphoreGive(mutex);
    return result;
}

esp_err_t show_mode(const char *mode)
{
    if (!mode) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!mutex || !device) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    snprintf(current_mode, sizeof(current_mode), "%s", mode);
    const esp_err_t result = power_save_enabled ? ESP_OK : draw_status_locked();
    xSemaphoreGive(mutex);
    return result;
}

esp_err_t set_power_save(bool enabled)
{
    if (!mutex || !device) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    if (power_save_enabled == enabled) {
        xSemaphoreGive(mutex);
        return ESP_OK;
    }

    transfer_error = ESP_OK;
    esp_err_t result = ESP_OK;
    if (enabled) {
        u8g2_ClearBuffer(&screen);
        u8g2_SendBuffer(&screen);
        result = transfer_error;
        if (result == ESP_OK) {
            transfer_error = ESP_OK;
            u8g2_SetPowerSave(&screen, 1);
            result = transfer_error;
        }
    } else {
        u8g2_SetPowerSave(&screen, 0);
        result = transfer_error;
        if (result == ESP_OK) {
            result = draw_status_locked();
        }
    }

    if (result == ESP_OK) {
        power_save_enabled = enabled;
    }
    xSemaphoreGive(mutex);
    return result;
}

}
