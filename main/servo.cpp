#include "servo.h"

#include <inttypes.h>

#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <driver/uart.h>
#include <esp_check.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <nvs.h>
#include <SCServo.h>

#include "board.h"

namespace servo {

static constexpr char TAG[] = "servo";
static constexpr char NVS_NAMESPACE[] = "servo";
static constexpr char BAUD_RATE_KEY[] = "baud_rate";
static constexpr char TELEMETRY_IDLE_INTERVAL_KEY[] = "poll_idle_ms";
static constexpr char TELEMETRY_MOVING_INTERVAL_KEY[] = "poll_move_ms";

static SMS_STS bus;
static SemaphoreHandle_t bus_mutex = nullptr;
static TaskHandle_t telemetry_task_handle = nullptr;
static TelemetryUpdateCallback telemetry_update_callback = nullptr;
static ServoStateArray detected_servos{};
static size_t detected_servo_count = 0;
static BusMetrics bus_metrics{};
static uint32_t configured_baud_rate = CONFIG_SERVO_BAUD_RATE;
static bool baud_rate_saved_in_nvs = false;
static uint32_t telemetry_idle_interval_ms = CONFIG_SERVO_TELEMETRY_IDLE_INTERVAL_MS;
static uint32_t telemetry_moving_interval_ms = CONFIG_SERVO_TELEMETRY_MOVING_INTERVAL_MS;
static bool telemetry_intervals_saved_in_nvs = false;
static constexpr uint32_t TELEMETRY_TASK_STACK_SIZE = 4096;
static constexpr uint32_t TELEMETRY_TASK_NOTIFY_RESCAN = 1U << 0;
static constexpr uint32_t TELEMETRY_TASK_NOTIFY_INTERVALS_CHANGED = 1U << 1;
static constexpr uint32_t TELEMETRY_TASK_NOTIFY_ALL =
    TELEMETRY_TASK_NOTIFY_RESCAN | TELEMETRY_TASK_NOTIFY_INTERVALS_CHANGED;
static constexpr uint8_t SERVO_STATUS_START_ADDRESS = SMS_STS_TORQUE_ENABLE;
static constexpr uint8_t SERVO_STATUS_READ_LENGTH =
    SMS_STS_PRESENT_CURRENT_H - SERVO_STATUS_START_ADDRESS + 1;
static_assert(SERVO_STATUS_START_ADDRESS == RAM_REGISTER_START_ADDRESS);
static_assert(SERVO_STATUS_READ_LENGTH == RAM_REGISTER_COUNT);
static_assert(2 + 6 + 17 + 5 + 6 == EEPROM_REGISTER_COUNT);
static constexpr size_t SYNC_READ_PACKET_OVERHEAD = 6;
static constexpr size_t SYNC_READ_BUFFER_SIZE =
    MAX_DETECTED_SERVOS * (SERVO_STATUS_READ_LENGTH + SYNC_READ_PACKET_OVERHEAD);
static constexpr size_t SERVO_UART_RX_BUFFER_SIZE =
    SYNC_READ_BUFFER_SIZE > 256 ? SYNC_READ_BUFFER_SIZE : 256;

static_assert(SYNC_READ_BUFFER_SIZE <= UINT16_MAX);
static uint64_t previous_rx_byte_count = 0;
static uint64_t previous_tx_byte_count = 0;
static uint64_t previous_bus_metrics_time_us = 0;
static bool bus_metrics_baseline_valid = false;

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

static bool is_valid_telemetry_intervals(uint32_t idle_ms, uint32_t moving_ms)
{
    return idle_ms >= MIN_TELEMETRY_POLL_INTERVAL_MS &&
           idle_ms <= MAX_TELEMETRY_POLL_INTERVAL_MS &&
           moving_ms >= MIN_TELEMETRY_POLL_INTERVAL_MS &&
           moving_ms <= idle_ms;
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

static esp_err_t load_telemetry_intervals(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    uint32_t idle_ms = 0;
    uint32_t moving_ms = 0;
    const esp_err_t idle_err = nvs_get_u32(handle, TELEMETRY_IDLE_INTERVAL_KEY, &idle_ms);
    const esp_err_t moving_err = nvs_get_u32(handle, TELEMETRY_MOVING_INTERVAL_KEY, &moving_ms);
    nvs_close(handle);

    if (idle_err == ESP_ERR_NVS_NOT_FOUND && moving_err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (idle_err != ESP_OK || moving_err != ESP_OK ||
        !is_valid_telemetry_intervals(idle_ms, moving_ms)) {
        ESP_LOGW(TAG, "Ignoring invalid saved servo telemetry intervals");
        return ESP_OK;
    }

    telemetry_idle_interval_ms = idle_ms;
    telemetry_moving_interval_ms = moving_ms;
    telemetry_intervals_saved_in_nvs = true;
    return ESP_OK;
}

static esp_err_t save_telemetry_intervals(uint32_t idle_ms, uint32_t moving_ms)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_u32(handle, TELEMETRY_IDLE_INTERVAL_KEY, idle_ms);
    if (err == ESP_OK) {
        err = nvs_set_u32(handle, TELEMETRY_MOVING_INTERVAL_KEY, moving_ms);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static esp_err_t clear_saved_telemetry_intervals(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_erase_key(handle, TELEMETRY_IDLE_INTERVAL_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_erase_key(handle, TELEMETRY_MOVING_INTERVAL_KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static int32_t decode_signed_register_word(const uint8_t *data, uint8_t address, uint8_t sign_bit)
{
    const size_t offset = address - SERVO_STATUS_START_ADDRESS;
    const uint16_t value = static_cast<uint16_t>(data[offset]) |
                          (static_cast<uint16_t>(data[offset + 1]) << 8);
    const uint16_t sign_mask = static_cast<uint16_t>(1U << sign_bit);
    if (value & sign_mask) {
        return -static_cast<int32_t>(value & static_cast<uint16_t>(~sign_mask));
    }
    return static_cast<int32_t>(value);
}

static uint32_t sync_read_timeout_ms(size_t servo_count)
{
    const uint64_t response_bytes =
        servo_count * (SERVO_STATUS_READ_LENGTH + SYNC_READ_PACKET_OVERHEAD);
    const uint64_t wire_time_ms =
        (response_bytes * 10 * 1000 + configured_baud_rate - 1) / configured_baud_rate;
    return static_cast<uint32_t>(wire_time_ms + servo_count + 5);
}

static void reset_bus_metrics_baseline_locked(void)
{
    previous_rx_byte_count = bus.getRxByteCount();
    previous_tx_byte_count = bus.getTxByteCount();
    previous_bus_metrics_time_us = static_cast<uint64_t>(esp_timer_get_time());
    bus_metrics = {};
    bus_metrics_baseline_valid = true;
}

static void update_bus_metrics(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
    const uint64_t rx_byte_count = bus.getRxByteCount();
    const uint64_t tx_byte_count = bus.getTxByteCount();
    if (bus_metrics_baseline_valid && now_us > previous_bus_metrics_time_us) {
        const uint64_t elapsed_us = now_us - previous_bus_metrics_time_us;
        const uint64_t rx_bytes = rx_byte_count - previous_rx_byte_count;
        const uint64_t tx_bytes = tx_byte_count - previous_tx_byte_count;
        const float bytes_per_second_scale = 1000000.0f / static_cast<float>(elapsed_us);
        bus_metrics.rx_bytes_per_second = static_cast<float>(rx_bytes) * bytes_per_second_scale;
        bus_metrics.tx_bytes_per_second = static_cast<float>(tx_bytes) * bytes_per_second_scale;

        const float total_bits_per_second =
            static_cast<float>(rx_bytes + tx_bytes) * 10.0f * bytes_per_second_scale;
        bus_metrics.utilization_percent =
            100.0f * total_bits_per_second / static_cast<float>(configured_baud_rate);
    }

    previous_rx_byte_count = rx_byte_count;
    previous_tx_byte_count = tx_byte_count;
    previous_bus_metrics_time_us = now_us;
    bus_metrics_baseline_valid = true;
    xSemaphoreGive(bus_mutex);
}

static uint32_t next_telemetry_interval_ms(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    bool moving_or_unknown = false;
    for (size_t i = 0; i < detected_servo_count; i++) {
        if (detected_servos[i].moving || !detected_servos[i].telemetry_valid) {
            moving_or_unknown = true;
            break;
        }
    }
    const uint32_t interval_ms =
        moving_or_unknown ? telemetry_moving_interval_ms : telemetry_idle_interval_ms;
    xSemaphoreGive(bus_mutex);
    return interval_ms;
}

static void publish_telemetry_update(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const TelemetryUpdateCallback callback = telemetry_update_callback;
    xSemaphoreGive(bus_mutex);
    if (callback) {
        callback();
    }
}

static void poll_telemetry(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (detected_servo_count == 0) {
        bus_metrics = {};
        xSemaphoreGive(bus_mutex);
        return;
    }

    std::array<uint8_t, MAX_DETECTED_SERVOS> servo_ids{};
    for (size_t i = 0; i < detected_servo_count; i++) {
        servo_ids[i] = detected_servos[i].id;
        detected_servos[i].telemetry_valid = false;
    }

    bus.syncReadRxBuffMax = static_cast<uint16_t>(
        detected_servo_count * (SERVO_STATUS_READ_LENGTH + SYNC_READ_PACKET_OVERHEAD));
    bus.syncTimeOut = sync_read_timeout_ms(detected_servo_count);
    const int received_length = bus.syncReadPacketTx(
        servo_ids.data(), static_cast<uint8_t>(detected_servo_count),
        SERVO_STATUS_START_ADDRESS, SERVO_STATUS_READ_LENGTH);
    if (received_length <= 0) {
        xSemaphoreGive(bus_mutex);
        return;
    }

    uint8_t response[SERVO_STATUS_READ_LENGTH];
    for (size_t i = 0; i < detected_servo_count; i++) {
        ServoState &state = detected_servos[i];
        if (bus.syncReadPacketRx(state.id, response) != SERVO_STATUS_READ_LENGTH) {
            continue;
        }

        for (size_t reg = 0; reg < RAM_REGISTER_COUNT; reg++) {
            state.ram_registers[reg] = response[reg];
        }
        state.torque_enabled = response[SMS_STS_TORQUE_ENABLE - SERVO_STATUS_START_ADDRESS] != 0;
        state.position = decode_signed_register_word(response, SMS_STS_PRESENT_POSITION_L, 15);
        state.speed = decode_signed_register_word(response, SMS_STS_PRESENT_SPEED_L, 15);
        state.load = decode_signed_register_word(response, SMS_STS_PRESENT_LOAD_L, 10);
        state.voltage = response[SMS_STS_PRESENT_VOLTAGE - SERVO_STATUS_START_ADDRESS];
        state.temperature = response[SMS_STS_PRESENT_TEMPERATURE - SERVO_STATUS_START_ADDRESS];
        state.moving = response[SMS_STS_MOVING - SERVO_STATUS_START_ADDRESS] != 0;
        state.current = decode_signed_register_word(response, SMS_STS_PRESENT_CURRENT_L, 15);
        state.telemetry_updated_at_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        state.telemetry_valid = true;
    }
    xSemaphoreGive(bus_mutex);
}

static void telemetry_task(void *)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    reset_bus_metrics_baseline_locked();
    xSemaphoreGive(bus_mutex);

    esp_err_t err = scan();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Initial servo scan failed: %s", esp_err_to_name(err));
    }

    while (true) {
        const TickType_t poll_started_at = xTaskGetTickCount();
        poll_telemetry();
        update_bus_metrics();
        publish_telemetry_update();

        const TickType_t interval_ticks =
            pdMS_TO_TICKS(next_telemetry_interval_ms());
        const TickType_t elapsed_ticks =
            static_cast<TickType_t>(xTaskGetTickCount() - poll_started_at);
        const TickType_t wait_ticks =
            interval_ticks > elapsed_ticks ? interval_ticks - elapsed_ticks : 0;
        uint32_t notification_value = 0;
        xTaskNotifyWait(0, TELEMETRY_TASK_NOTIFY_ALL, &notification_value,
                        wait_ticks);
        if (notification_value & TELEMETRY_TASK_NOTIFY_RESCAN) {
            err = scan();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Requested servo rescan failed: %s", esp_err_to_name(err));
            }
        }
    }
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
    ESP_RETURN_ON_FALSE(is_valid_telemetry_intervals(
                            CONFIG_SERVO_TELEMETRY_IDLE_INTERVAL_MS,
                            CONFIG_SERVO_TELEMETRY_MOVING_INTERVAL_MS),
                        ESP_ERR_INVALID_ARG, TAG, "Invalid configured servo telemetry intervals");
    ESP_RETURN_ON_ERROR(load_telemetry_intervals(), TAG,
                        "Failed to load servo telemetry intervals");

    ESP_LOGI(TAG, "Servo UART init (UART%d, %d baud, tx=%d, rx=%d)",
             board::SERVO_UART_PORT, configured_baud_rate, board::SERVO_TX_PIN, board::SERVO_RX_PIN);

    if (!uart_is_driver_installed(board::SERVO_UART_PORT)) {
        ESP_RETURN_ON_ERROR(uart_driver_install(board::SERVO_UART_PORT,
                                                static_cast<int>(SERVO_UART_RX_BUFFER_SIZE),
                                                256, 0, nullptr, 0),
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
    bus.syncReadRxBuff = nullptr;
    bus.syncReadBegin(static_cast<uint8_t>(MAX_DETECTED_SERVOS),
                      SERVO_STATUS_READ_LENGTH, telemetry_idle_interval_ms);
    ESP_RETURN_ON_FALSE(bus.syncReadRxBuff, ESP_ERR_NO_MEM, TAG,
                        "Failed to allocate servo sync-read buffer");
    if (xTaskCreate(telemetry_task, "servo_telemetry", TELEMETRY_TASK_STACK_SIZE,
                    nullptr, 3, &telemetry_task_handle) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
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
        reset_bus_metrics_baseline_locked();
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
        reset_bus_metrics_baseline_locked();
    }
    xSemaphoreGive(bus_mutex);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "Servo baud rate restored to configured default (%d)", CONFIG_SERVO_BAUD_RATE);
    return ESP_OK;
}

esp_err_t get_telemetry_intervals(TelemetryIntervals *intervals)
{
    ESP_RETURN_ON_FALSE(intervals, ESP_ERR_INVALID_ARG, TAG,
                        "Servo telemetry intervals output is null");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    intervals->idle_ms = telemetry_idle_interval_ms;
    intervals->moving_ms = telemetry_moving_interval_ms;
    intervals->idle_default_ms = CONFIG_SERVO_TELEMETRY_IDLE_INTERVAL_MS;
    intervals->moving_default_ms = CONFIG_SERVO_TELEMETRY_MOVING_INTERVAL_MS;
    intervals->saved_in_nvs = telemetry_intervals_saved_in_nvs;
    xSemaphoreGive(bus_mutex);
    return ESP_OK;
}

esp_err_t set_telemetry_intervals(uint32_t idle_ms, uint32_t moving_ms)
{
    if (!is_valid_telemetry_intervals(idle_ms, moving_ms)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bus_mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const esp_err_t err = save_telemetry_intervals(idle_ms, moving_ms);
    if (err == ESP_OK) {
        telemetry_idle_interval_ms = idle_ms;
        telemetry_moving_interval_ms = moving_ms;
        telemetry_intervals_saved_in_nvs = true;
    }
    xSemaphoreGive(bus_mutex);
    if (err != ESP_OK) {
        return err;
    }

    if (telemetry_task_handle) {
        xTaskNotify(telemetry_task_handle, TELEMETRY_TASK_NOTIFY_INTERVALS_CHANGED, eSetBits);
    }
    ESP_LOGI(TAG, "Servo telemetry intervals set to idle=%" PRIu32 " ms, moving=%" PRIu32 " ms",
             idle_ms, moving_ms);
    return ESP_OK;
}

esp_err_t reset_telemetry_intervals(void)
{
    if (!bus_mutex) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const esp_err_t err = clear_saved_telemetry_intervals();
    if (err == ESP_OK) {
        telemetry_idle_interval_ms = CONFIG_SERVO_TELEMETRY_IDLE_INTERVAL_MS;
        telemetry_moving_interval_ms = CONFIG_SERVO_TELEMETRY_MOVING_INTERVAL_MS;
        telemetry_intervals_saved_in_nvs = false;
    }
    xSemaphoreGive(bus_mutex);
    if (err != ESP_OK) {
        return err;
    }

    if (telemetry_task_handle) {
        xTaskNotify(telemetry_task_handle, TELEMETRY_TASK_NOTIFY_INTERVALS_CHANGED, eSetBits);
    }
    ESP_LOGI(TAG, "Servo telemetry intervals restored to configured defaults");
    return ESP_OK;
}

esp_err_t set_telemetry_update_callback(TelemetryUpdateCallback callback)
{
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    telemetry_update_callback = callback;
    xSemaphoreGive(bus_mutex);
    return ESP_OK;
}


esp_err_t scan(uint8_t first_id, uint8_t last_id)
{
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");
    ESP_RETURN_ON_FALSE(first_id <= last_id && last_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG, "Invalid ID range");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    detected_servos.fill(ServoState{});
    detected_servo_count = 0;
    size_t found_count = 0;
    for (int id = first_id; id <= last_id; id++) {
        if (bus.Ping(id) != id) {
            continue;
        }

        found_count++;
        if (detected_servo_count == MAX_DETECTED_SERVOS) {
            continue;
        }

        ServoState result{};
        result.id = static_cast<uint8_t>(id);
        uint8_t model[2];
        if (bus.Read(id, SMS_STS_MODEL_L, model, sizeof(model)) == sizeof(model)) {
            result.model_l = model[0];
            result.model_h = model[1];
            result.model_valid = true;
        }
        ESP_LOGD(TAG, "Found servo %d", id);
        detected_servos[detected_servo_count++] = result;
    }
    xSemaphoreGive(bus_mutex);

    ESP_LOGI(TAG, "Scan of IDs %u-%u found %u servo(s); stored %u of %u",
             first_id, last_id, static_cast<unsigned>(found_count),
             static_cast<unsigned>(detected_servo_count),
             static_cast<unsigned>(MAX_DETECTED_SERVOS));
    if (found_count > MAX_DETECTED_SERVOS) {
        ESP_LOGW(TAG, "Servo state capacity reached; additional servos were not stored");
    }
    return ESP_OK;
}

esp_err_t get_states(ServoStateArray &states, size_t *count)
{
    ESP_RETURN_ON_FALSE(count, ESP_ERR_INVALID_ARG, TAG, "Servo state count output is null");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    states = detected_servos;
    *count = detected_servo_count;
    xSemaphoreGive(bus_mutex);
    return ESP_OK;
}

esp_err_t read_eeprom_registers(uint8_t servo_id, EepromRegisterArray *registers)
{
    ESP_RETURN_ON_FALSE(registers, ESP_ERR_INVALID_ARG, TAG,
                        "EEPROM register output is null");
    ESP_RETURN_ON_FALSE(servo_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Invalid servo ID for EEPROM register read");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    bool servo_detected = false;
    for (size_t i = 0; i < detected_servo_count; i++) {
        if (detected_servos[i].id == servo_id) {
            servo_detected = true;
            break;
        }
    }
    if (!servo_detected) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_FOUND;
    }

    uint8_t firmware_version[2] = {};
    uint8_t servo_settings[6] = {};
    uint8_t limits_and_tuning[17] = {};
    uint8_t protection_and_resolution[5] = {};
    uint8_t offset_and_mode[6] = {};
    const bool read_succeeded =
        bus.Read(servo_id, 0, firmware_version, 2) == 2 &&
        bus.Read(servo_id, 3, servo_settings, 6) == 6 &&
        bus.Read(servo_id, 9, limits_and_tuning, 17) == 17 &&
        bus.Read(servo_id, 26, protection_and_resolution, 5) == 5 &&
        bus.Read(servo_id, 31, offset_and_mode, 6) == 6;
    const uint8_t protocol_error = bus.getLastError();
    xSemaphoreGive(bus_mutex);
    if (!read_succeeded) {
        ESP_LOGW(TAG, "EEPROM register read failed for servo %u (protocol error %u)",
                 static_cast<unsigned>(servo_id),
                 static_cast<unsigned>(protocol_error));
        return ESP_FAIL;
    }

    EepromRegisterArray result{};
    size_t index = 0;
    const auto append_block = [&result, &index](uint8_t start_address,
                                                const uint8_t *values,
                                                size_t length) {
        for (size_t i = 0; i < length; i++) {
            result[index++] = {
                static_cast<uint8_t>(start_address + i),
                values[i]
            };
        }
    };
    append_block(0, firmware_version, sizeof(firmware_version));
    append_block(3, servo_settings, sizeof(servo_settings));
    append_block(9, limits_and_tuning, sizeof(limits_and_tuning));
    append_block(26, protection_and_resolution, sizeof(protection_and_resolution));
    append_block(31, offset_and_mode, sizeof(offset_and_mode));
    *registers = result;
    return ESP_OK;
}

esp_err_t get_bus_metrics(BusMetrics *metrics)
{
    ESP_RETURN_ON_FALSE(metrics, ESP_ERR_INVALID_ARG, TAG, "Bus metrics output is null");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    *metrics = bus_metrics;
    xSemaphoreGive(bus_mutex);
    return ESP_OK;
}

esp_err_t request_rescan(void)
{
    ESP_RETURN_ON_FALSE(telemetry_task_handle, ESP_ERR_INVALID_STATE, TAG,
                        "Servo telemetry task not initialized");
    xTaskNotify(telemetry_task_handle, TELEMETRY_TASK_NOTIFY_RESCAN, eSetBits);
    return ESP_OK;
}

}
