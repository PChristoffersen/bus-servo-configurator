#include "servo.h"

#include <inttypes.h>
#include <algorithm>
#include <atomic>

#include "sdkconfig.h"
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <driver/uart.h>
#include <esp_check.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <nvs.h>
#include <SCSPacket.h>
#include <SCServo.h>
#include <SMS_STS_Ex.h>

#include "board.h"
#include "telemetry_history.h"
#include "packet_log.h"

namespace servo {

static constexpr char TAG[] = "servo";
static constexpr char NVS_NAMESPACE[] = "servo";
static constexpr char BAUD_RATE_KEY[] = "baud_rate";
static constexpr char TELEMETRY_IDLE_INTERVAL_KEY[] = "poll_idle_ms";
static constexpr char TELEMETRY_MOVING_INTERVAL_KEY[] = "poll_move_ms";

static SMS_STS_Ex bus;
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
static constexpr uint32_t TELEMETRY_TASK_NOTIFY_POLL_NOW = 1U << 2;
static constexpr uint32_t TELEMETRY_TASK_NOTIFY_ALL =
    TELEMETRY_TASK_NOTIFY_RESCAN | TELEMETRY_TASK_NOTIFY_INTERVALS_CHANGED |
    TELEMETRY_TASK_NOTIFY_POLL_NOW;
static constexpr uint8_t SERVO_STATUS_START_ADDRESS = SMS_STS_STATUS_START;
static constexpr uint8_t SERVO_STATUS_READ_LENGTH = SMS_STS_STATUS_LEN;
static_assert(SERVO_STATUS_START_ADDRESS == RAM_REGISTER_START_ADDRESS);
static_assert(SERVO_STATUS_READ_LENGTH == RAM_REGISTER_COUNT);
static_assert(SMS_STS_EPROM_REGISTER_COUNT == EEPROM_REGISTER_COUNT);
static_assert(SMS_STS_BAUD_RATE_CODE_COUNT == SERVO_EEPROM_BAUD_RATE_COUNT);
static_assert([] {
    for (size_t i = 0; i < SMS_STS_BAUD_RATE_CODE_COUNT; i++) {
        if (BAUD_RATES[i] != SMS_STS_Ex::BaudRateCodes[i]) return false;
    }
    return true;
}(), "BAUD_RATES must start with the servo baud rate codes");
static constexpr size_t SYNC_READ_BUFFER_SIZE =
    SMS_STS_Ex::syncReadResponseSize(MAX_DETECTED_SERVOS, SERVO_STATUS_READ_LENGTH);
static constexpr size_t SERVO_UART_RX_BUFFER_SIZE =
    SYNC_READ_BUFFER_SIZE > 256 ? SYNC_READ_BUFFER_SIZE : 256;

static_assert(SYNC_READ_BUFFER_SIZE <= UINT16_MAX);
static uint64_t previous_rx_byte_count = 0;
static uint64_t previous_tx_byte_count = 0;
static uint64_t previous_bus_metrics_time_us = 0;
static bool bus_metrics_baseline_valid = false;

static constexpr uint32_t PASSTHROUGH_METRICS_INTERVAL_MS = 250;
static constexpr uint32_t PASSTHROUGH_READ_TIMEOUT_MS = 20;
static constexpr uint32_t PASSTHROUGH_STOP_TIMEOUT_MS = 1000;
static constexpr uint32_t PASSTHROUGH_TASK_STACK_SIZE = 4096;
static constexpr UBaseType_t PASSTHROUGH_TASK_PRIORITY = 12;
static constexpr size_t PASSTHROUGH_CHUNK_SIZE = 256;
static constexpr EventBits_t PASSTHROUGH_TO_SERVO_DONE = BIT0;
static constexpr EventBits_t PASSTHROUGH_TO_HOST_DONE = BIT1;
static constexpr EventBits_t SNOOP_DONE = BIT2;
// Replies start within ~1 ms of the request; a later identical-looking packet is a retry.
static constexpr uint32_t SNOOP_REPLY_WINDOW_MS = 10;
// Set while passthrough or snoop owns the bus. Written under bus_mutex; read
// lock-free by the forwarding, snoop and telemetry tasks.
static std::atomic<bool> bus_claimed{false};
static std::atomic<bool> passthrough_stop_requested{false};
static EventGroupHandle_t passthrough_events = nullptr;
static EventBits_t passthrough_running_tasks = 0;
static uart_port_t passthrough_host_port = UART_NUM_MAX;
static portMUX_TYPE passthrough_counter_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t passthrough_rx_byte_count = 0;
static uint64_t passthrough_tx_byte_count = 0;

static constexpr UBaseType_t SNIFF_QUEUE_LENGTH = 64;
static constexpr uint8_t SERVO_BROADCAST_ID = 0xFE;
static QueueHandle_t sniff_queue = nullptr;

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

static int32_t decode_status_word(const uint8_t *status, uint8_t address, uint8_t sign_bit)
{
    return bus.decodeSignedWord(&status[address - SERVO_STATUS_START_ADDRESS], sign_bit);
}

static void add_passthrough_bytes(uint64_t *counter, int count)
{
    portENTER_CRITICAL(&passthrough_counter_mux);
    *counter += static_cast<uint64_t>(count);
    portEXIT_CRITICAL(&passthrough_counter_mux);
}

static void get_total_byte_counts(uint64_t *rx_byte_count, uint64_t *tx_byte_count)
{
    portENTER_CRITICAL(&passthrough_counter_mux);
    const uint64_t forwarded_rx = passthrough_rx_byte_count;
    const uint64_t forwarded_tx = passthrough_tx_byte_count;
    portEXIT_CRITICAL(&passthrough_counter_mux);
    *rx_byte_count = bus.getRxByteCount() + forwarded_rx;
    *tx_byte_count = bus.getTxByteCount() + forwarded_tx;
}

static void reset_bus_metrics_baseline_locked(void)
{
    get_total_byte_counts(&previous_rx_byte_count, &previous_tx_byte_count);
    previous_bus_metrics_time_us = static_cast<uint64_t>(esp_timer_get_time());
    bus_metrics = {};
    bus_metrics_baseline_valid = true;
}

static void update_bus_metrics(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
    uint64_t rx_byte_count = 0;
    uint64_t tx_byte_count = 0;
    get_total_byte_counts(&rx_byte_count, &tx_byte_count);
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

static void decode_ram_registers(ServoState *state)
{
    const uint8_t *ram = state->ram_registers.data();
    state->torque_enabled = ram[SMS_STS_TORQUE_ENABLE - SERVO_STATUS_START_ADDRESS] != 0;
    state->position = decode_status_word(ram, SMS_STS_PRESENT_POSITION_L,
                                         SMS_STS_POSITION_SIGN_BIT);
    state->speed = decode_status_word(ram, SMS_STS_PRESENT_SPEED_L, SMS_STS_SPEED_SIGN_BIT);
    state->load = decode_status_word(ram, SMS_STS_PRESENT_LOAD_L, SMS_STS_LOAD_SIGN_BIT);
    state->voltage = ram[SMS_STS_PRESENT_VOLTAGE - SERVO_STATUS_START_ADDRESS];
    state->temperature = ram[SMS_STS_PRESENT_TEMPERATURE - SERVO_STATUS_START_ADDRESS];
    state->moving = ram[SMS_STS_MOVING - SERVO_STATUS_START_ADDRESS] != 0;
    state->status_flags = ram[SMS_STS_SERVO_STATUS - SERVO_STATUS_START_ADDRESS];
    state->current = decode_status_word(ram, SMS_STS_PRESENT_CURRENT_L,
                                        SMS_STS_CURRENT_SIGN_BIT);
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

static void request_telemetry_poll(void)
{
    if (telemetry_task_handle) {
        xTaskNotify(telemetry_task_handle, TELEMETRY_TASK_NOTIFY_POLL_NOW, eSetBits);
    }
}

static void poll_telemetry(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return;
    }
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

    const int received_length = bus.syncReadPacketTx(
        servo_ids.data(), static_cast<uint8_t>(detected_servo_count),
        SERVO_STATUS_START_ADDRESS, SERVO_STATUS_READ_LENGTH, configured_baud_rate);
    if (received_length <= 0) {
        xSemaphoreGive(bus_mutex);
        return;
    }

    uint8_t response[SERVO_STATUS_READ_LENGTH];
    for (size_t i = 0; i < detected_servo_count; i++) {
        ServoState &state = detected_servos[i];
        if (!state.mode_valid) {
            uint8_t mode = 0;
            if (bus.Read(state.id, SMS_STS_MODE, &mode, sizeof(mode)) == sizeof(mode)) {
                state.mode = mode;
                state.mode_valid = true;
            }
        }
        if (bus.syncReadPacketRx(state.id, response) != SERVO_STATUS_READ_LENGTH) {
            continue;
        }

        for (size_t reg = 0; reg < RAM_REGISTER_COUNT; reg++) {
            state.ram_registers[reg] = response[reg];
        }
        decode_ram_registers(&state);
        state.telemetry_updated_at_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        state.telemetry_valid = true;
    }
    xSemaphoreGive(bus_mutex);
}

static void process_sniffed_packets(uint32_t duration_ms);

static int16_t history_value(int32_t value, bool fresh)
{
    if (!fresh) {
        return telemetry_history::MISSING;
    }
    return static_cast<int16_t>(std::clamp<int32_t>(value, -INT16_MAX, INT16_MAX));
}

/* Record one history row per sample interval. Only values refreshed since the
 * previous row are recorded; in passthrough/snoop that depends on what the
 * other controller reads. */
static void record_history_sample(void)
{
    static uint32_t last_sample_ms = 0;
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    if (last_sample_ms != 0 && now_ms - last_sample_ms < telemetry_history::SAMPLE_INTERVAL_MS) {
        return;
    }
    last_sample_ms = now_ms;
    constexpr uint32_t max_age_ms = telemetry_history::SAMPLE_INTERVAL_MS + 500;

    std::array<telemetry_history::Sample, MAX_DETECTED_SERVOS> samples{};
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    const size_t count = std::min(detected_servo_count, telemetry_history::MAX_SERVOS);
    for (size_t i = 0; i < count; i++) {
        const ServoState &state = detected_servos[i];
        const auto fresh = [&](SniffedField field) {
            if (!state.sniffed) {
                return state.telemetry_valid &&
                       now_ms - static_cast<uint32_t>(state.telemetry_updated_at_ms) <= 2 * max_age_ms;
            }
            return (state.sniffed_fields & (1U << field)) != 0 &&
                   now_ms - state.sniffed_field_at_ms[field] <= max_age_ms;
        };
        samples[i] = {state.id, history_value(state.position, fresh(SNIFFED_POSITION)),
                      history_value(state.load, fresh(SNIFFED_LOAD)),
                      history_value(state.current, fresh(SNIFFED_CURRENT))};
    }
    xSemaphoreGive(bus_mutex);
    telemetry_history::record(now_ms, samples.data(), count);
}

static void telemetry_task(void *)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    reset_bus_metrics_baseline_locked();
    xSemaphoreGive(bus_mutex);

    esp_err_t err = ESP_OK;
    if (!bus_claimed) {
        err = scan();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Initial servo scan failed: %s", esp_err_to_name(err));
        }
    }

    while (true) {
        if (bus_claimed) {
            // Bus polling is paused; servo state comes from sniffed PC traffic instead.
            process_sniffed_packets(PASSTHROUGH_METRICS_INTERVAL_MS);
            update_bus_metrics();
            record_history_sample();
            publish_telemetry_update();
            continue;
        }

        const TickType_t poll_started_at = xTaskGetTickCount();
        poll_telemetry();
        update_bus_metrics();
        record_history_sample();
        publish_telemetry_update();

        const TickType_t interval_ticks = pdMS_TO_TICKS(next_telemetry_interval_ms());
        const TickType_t elapsed_ticks =
            static_cast<TickType_t>(xTaskGetTickCount() - poll_started_at);
        const TickType_t wait_ticks =
            interval_ticks > elapsed_ticks ? interval_ticks - elapsed_ticks : 0;
        uint32_t notification_value = 0;
        xTaskNotifyWait(0, TELEMETRY_TASK_NOTIFY_ALL, &notification_value,
                        wait_ticks);
        if ((notification_value & TELEMETRY_TASK_NOTIFY_RESCAN) && !bus_claimed) {
            err = scan();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Requested servo rescan failed: %s", esp_err_to_name(err));
            }
        }
    }
}

/* --------------------------------------------------------------------------------
 * Passthrough sniffing
 *
 * Each forwarding task decodes its direction into packets (SCSPacketDecoder)
 * and queues them. The telemetry task pairs requests with replies in arrival
 * order (SCSReplyMatcher) and applies register reads to the servo states.
 * -------------------------------------------------------------------------------- */

enum class SniffSource : uint8_t {
    Host,   // Passthrough: from the PC
    Servo,  // Passthrough: from the servo bus
    Bus,    // Snoop: requests and replies share the bus line
};

enum class SniffKind : uint8_t {
    Packet,
    BadChecksum,
    Noise,  // skipped holds the number of bytes outside packet frames
};

struct SniffPacket {
    SniffSource source;
    SniffKind kind;
    uint16_t skipped;
    uint32_t at_ms;
    uint64_t at_us;  // Estimated time the last byte arrived
    SCSPacket packet;
};

// Packets that did not fit in the sniff queue, reported in the packet log.
static std::atomic<uint32_t> sniff_dropped_count{0};

struct SniffFieldRange {
    uint8_t address;
    uint8_t size;
};

static constexpr SniffFieldRange SNIFFED_FIELD_RANGES[SNIFFED_FIELD_COUNT] {
    {SMS_STS_TORQUE_ENABLE, 1},
    {SMS_STS_PRESENT_POSITION_L, 2},
    {SMS_STS_PRESENT_SPEED_L, 2},
    {SMS_STS_PRESENT_LOAD_L, 2},
    {SMS_STS_PRESENT_VOLTAGE, 1},
    {SMS_STS_PRESENT_TEMPERATURE, 1},
    {SMS_STS_MOVING, 1},
    {SMS_STS_PRESENT_CURRENT_L, 2},
    {SMS_STS_SERVO_STATUS, 1},
};

// Only used by the telemetry task, which consumes the sniff queue in order.
static SCSReplyMatcher sniff_matcher;

static uint32_t sniff_now_ms(void)
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

static void queue_sniff_item(const SniffPacket &item)
{
    // Never block forwarding; a dropped packet only costs a telemetry sample and a log entry.
    if (xQueueSend(sniff_queue, &item, 0) != pdTRUE) {
        sniff_dropped_count.fetch_add(1, std::memory_order_relaxed);
    }
}

static void feed_sniff_decoder(SCSPacketDecoder *decoder, const uint8_t *bytes, int count,
                               SniffSource source)
{
    /* The chunk was read just now; earlier bytes arrived one character time
     * (10 bits) apart before that. Gaps inside the chunk are not visible. */
    const uint64_t read_at_us = static_cast<uint64_t>(esp_timer_get_time());
    const uint64_t byte_ns = 10'000'000'000ULL / configured_baud_rate;
    SniffPacket item;
    item.source = source;
    for (int i = 0; i < count; i++) {
        const SCSDecodeResult result = decoder->decode(bytes[i], &item.packet);
        if (result == SCSDecodeResult::None) {
            continue;
        }
        item.at_us = read_at_us - (static_cast<uint64_t>(count - 1 - i) * byte_ns) / 1000;
        item.at_ms = static_cast<uint32_t>(item.at_us / 1000);
        const uint32_t skipped = decoder->takeSkippedBytes();
        if (skipped > 0) {
            SniffPacket noise = item;
            noise.kind = SniffKind::Noise;
            noise.skipped = static_cast<uint16_t>(std::min<uint32_t>(skipped, UINT16_MAX));
            queue_sniff_item(noise);
        }
        item.kind = result == SCSDecodeResult::Packet ? SniffKind::Packet : SniffKind::BadChecksum;
        item.skipped = 0;
        queue_sniff_item(item);
    }
}

static ServoState *find_or_add_sniffed_servo_locked(uint8_t id)
{
    for (size_t i = 0; i < detected_servo_count; i++) {
        if (detected_servos[i].id == id) {
            return &detected_servos[i];
        }
    }
    if (id > MAX_ID || detected_servo_count == MAX_DETECTED_SERVOS) {
        return nullptr;
    }
    ServoState &state = detected_servos[detected_servo_count++];
    state = ServoState{};
    state.id = id;
    state.sniffed = true;
    return &state;
}

static void apply_sniffed_registers_locked(ServoState *state, uint8_t address,
                                           const uint8_t *values, uint8_t length,
                                           uint32_t at_ms)
{
    const uint32_t end = static_cast<uint32_t>(address) + length;
    for (uint32_t reg = address; reg < end; reg++) {
        if (reg >= RAM_REGISTER_START_ADDRESS && reg <= RAM_REGISTER_END_ADDRESS) {
            state->ram_registers[reg - RAM_REGISTER_START_ADDRESS] = values[reg - address];
        }
    }

    const auto covers = [address, end](uint8_t field_address, uint8_t size) {
        return address <= field_address && field_address + size <= end;
    };
    bool telemetry_changed = false;
    for (size_t field = 0; field < SNIFFED_FIELD_COUNT; field++) {
        if (covers(SNIFFED_FIELD_RANGES[field].address, SNIFFED_FIELD_RANGES[field].size)) {
            state->sniffed_fields |= static_cast<uint16_t>(1U << field);
            state->sniffed_field_at_ms[field] = at_ms;
            telemetry_changed = true;
        }
    }
    if (telemetry_changed) {
        decode_ram_registers(state);
    }
    if (covers(SMS_STS_MODEL_L, 2)) {
        state->model_l = values[SMS_STS_MODEL_L - address];
        state->model_h = values[SMS_STS_MODEL_L + 1 - address];
        state->model_valid = true;
    }
    if (covers(SMS_STS_MODE, 1)) {
        state->mode = values[SMS_STS_MODE - address];
        state->mode_valid = true;
    }
}

static void handle_sniffed_reply(const SniffPacket &item)
{
    SCSReplyMatch match;
    if (!sniff_matcher.onReply(item.packet, item.at_ms, &match)) {
        return;
    }

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        ServoState *state = find_or_add_sniffed_servo_locked(match.ID);
        if (state) {
            state->sniffed_seen_at_ms = item.at_ms;
            if (match.HasRegisters) {
                apply_sniffed_registers_locked(state, match.Address, match.Data, match.Length,
                                               item.at_ms);
            }
            // Every reply carries the servo status bits in its error byte.
            state->status_flags = item.packet.Code;
            state->ram_registers[SMS_STS_SERVO_STATUS - RAM_REGISTER_START_ADDRESS] = item.packet.Code;
            state->sniffed_fields |= static_cast<uint16_t>(1U << SNIFFED_STATUS);
            state->sniffed_field_at_ms[SNIFFED_STATUS] = item.at_ms;
        }
    }
    xSemaphoreGive(bus_mutex);
}

static packet_log::Source log_source(SniffSource source)
{
    switch (source) {
    case SniffSource::Host: return packet_log::Source::Host;
    case SniffSource::Servo: return packet_log::Source::Servo;
    default: return packet_log::Source::Bus;
    }
}

/* Requests that always get a reply (PING, READ, SYNC_READ), used to log missing replies. */
static struct {
    bool active;
    uint8_t instruction;
    packet_log::Source source;
    uint64_t at_us;
    uint8_t count;
    uint8_t ids[SCSPacket::MAX_PARAMS];
} awaited_replies = {};

/* Last request on a shared line, to recognise the status reply to WRITE-type
 * instructions, which the reply matcher does not track. */
static struct {
    bool valid;
    bool answered;
    uint8_t id;
    uint8_t instruction;
    uint64_t at_us;
} last_bus_request = {};

static bool is_instruction(uint8_t code)
{
    switch (code) {
    case INST_PING: case INST_READ: case INST_WRITE: case INST_REG_WRITE: case INST_REG_ACTION:
    case INST_RECOVERY: case INST_RESET: case INST_CAL: case INST_SYNC_READ: case INST_SYNC_WRITE:
        return true;
    default:
        return false;
    }
}

static bool is_status_reply(const SniffPacket &item)
{
    const SCSPacket &packet = item.packet;
    if (item.source != SniffSource::Bus || !last_bus_request.valid || last_bus_request.answered ||
        last_bus_request.id == SERVO_BROADCAST_ID || packet.ID != last_bus_request.id ||
        packet.ParamCount != 0 || item.at_us - last_bus_request.at_us > SNOOP_REPLY_WINDOW_MS * 1000ULL) {
        return false;
    }
    switch (last_bus_request.instruction) {
    case INST_WRITE: case INST_REG_WRITE: case INST_REG_ACTION: case INST_RECOVERY: case INST_RESET:
    case INST_CAL:
        break;
    default:
        return false;
    }
    // A status byte can equal an instruction code; a resend comes later than a reply would.
    return !(is_instruction(packet.Code) &&
             item.at_us - last_bus_request.at_us >= SCSReplyMatcher::RETRY_MIN_GAP_MS * 1000ULL);
}

static void log_missing_replies(uint64_t now_us, bool force)
{
    if (!awaited_replies.active ||
        (!force && now_us - awaited_replies.at_us < SNOOP_REPLY_WINDOW_MS * 1000ULL)) {
        return;
    }
    for (uint8_t i = 0; i < awaited_replies.count; i++) {
        packet_log::add(packet_log::Kind::MissingReply, awaited_replies.source,
                        awaited_replies.at_us + SNOOP_REPLY_WINDOW_MS * 1000ULL,
                        awaited_replies.ids[i], awaited_replies.instruction,
                        SNOOP_REPLY_WINDOW_MS, nullptr);
    }
    awaited_replies.active = false;
}

static void log_sniffed_request(const SniffPacket &item)
{
    log_missing_replies(item.at_us, true);
    const SCSPacket &packet = item.packet;
    last_bus_request = {true, false, packet.ID, packet.Code, item.at_us};
    packet_log::add(packet_log::Kind::Request, log_source(item.source), item.at_us, packet.ID,
                    packet.Code, 0, &packet);

    awaited_replies.count = 0;
    if ((packet.Code == INST_PING || packet.Code == INST_READ) && packet.ID != SERVO_BROADCAST_ID) {
        awaited_replies.ids[awaited_replies.count++] = packet.ID;
    } else if (packet.Code == INST_SYNC_READ && packet.ParamCount > 2 && !packet.Truncated) {
        awaited_replies.count = packet.ParamCount - 2;
        memcpy(awaited_replies.ids, packet.Params + 2, awaited_replies.count);
    }
    awaited_replies.active = awaited_replies.count > 0;
    awaited_replies.instruction = packet.Code;
    awaited_replies.source = log_source(item.source);
    awaited_replies.at_us = item.at_us;
}

static void log_sniffed_reply(const SniffPacket &item)
{
    const SCSPacket &packet = item.packet;
    last_bus_request.answered = true;
    packet_log::add(packet_log::Kind::Reply, log_source(item.source), item.at_us, packet.ID,
                    packet.Code, 0, &packet);
    if (!awaited_replies.active) {
        return;
    }
    for (uint8_t i = 0; i < awaited_replies.count; i++) {
        if (awaited_replies.ids[i] == packet.ID) {
            awaited_replies.ids[i] = awaited_replies.ids[--awaited_replies.count];
            break;
        }
    }
    awaited_replies.active = awaited_replies.count > 0;
}

static void log_sniff_item(const SniffPacket &item)
{
    const uint32_t dropped = sniff_dropped_count.exchange(0, std::memory_order_relaxed);
    if (dropped > 0) {
        packet_log::add(packet_log::Kind::Dropped, log_source(item.source), item.at_us, 0, 0,
                        static_cast<uint16_t>(std::min<uint32_t>(dropped, UINT16_MAX)), nullptr);
    }
    if (item.kind == SniffKind::Noise) {
        packet_log::add(packet_log::Kind::Noise, log_source(item.source), item.at_us, 0, 0,
                        item.skipped, nullptr);
    } else if (item.kind == SniffKind::BadChecksum) {
        packet_log::add(packet_log::Kind::BadChecksum, log_source(item.source), item.at_us,
                        item.packet.ID, item.packet.Code, item.packet.Checksum, &item.packet);
    }
}

static void process_sniffed_packets(uint32_t duration_ms)
{
    const TickType_t started_at = xTaskGetTickCount();
    const TickType_t duration = pdMS_TO_TICKS(duration_ms);
    SniffPacket item;
    while (bus_claimed) {
        const TickType_t elapsed = xTaskGetTickCount() - started_at;
        if (elapsed >= duration ||
            xQueueReceive(sniff_queue, &item, duration - elapsed) != pdTRUE) {
            break;
        }
        log_missing_replies(item.at_us, false);
        log_sniff_item(item);
        if (item.kind != SniffKind::Packet) {
            continue;
        }
        const bool is_reply = item.source == SniffSource::Servo ||
            (item.source == SniffSource::Bus &&
             (sniff_matcher.isExpectedReply(item.packet, item.at_ms, SNOOP_REPLY_WINDOW_MS) ||
              is_status_reply(item)));
        if (is_reply) {
            log_sniffed_reply(item);
            handle_sniffed_reply(item);
        } else {
            log_sniffed_request(item);
            sniff_matcher.onRequest(item.packet, item.at_ms);
        }
    }
    log_missing_replies(static_cast<uint64_t>(esp_timer_get_time()), false);
}

struct PassthroughRoute {
    bool to_servo;
    EventBits_t done_bit;
};

static constexpr PassthroughRoute PASSTHROUGH_TO_SERVO_ROUTE{true, PASSTHROUGH_TO_SERVO_DONE};
static constexpr PassthroughRoute PASSTHROUGH_TO_HOST_ROUTE{false, PASSTHROUGH_TO_HOST_DONE};

static void passthrough_task(void *arg)
{
    const auto *route = static_cast<const PassthroughRoute *>(arg);
    const uart_port_t source = route->to_servo ? passthrough_host_port : board::SERVO_UART_PORT;
    const uart_port_t destination =
        route->to_servo ? board::SERVO_UART_PORT : passthrough_host_port;
    uint64_t *counter = route->to_servo ? &passthrough_tx_byte_count : &passthrough_rx_byte_count;
    uint8_t buffer[PASSTHROUGH_CHUNK_SIZE];
    SCSPacketDecoder decoder;

    while (!passthrough_stop_requested) {
        // Block for the first byte, then drain whatever else is already buffered.
        int length = uart_read_bytes(source, buffer, 1, pdMS_TO_TICKS(PASSTHROUGH_READ_TIMEOUT_MS));
        if (length <= 0) {
            continue;
        }
        size_t buffered = 0;
        if (uart_get_buffered_data_len(source, &buffered) == ESP_OK && buffered > 0) {
            const size_t extra = std::min(buffered, sizeof(buffer) - 1);
            const int extra_length = uart_read_bytes(source, buffer + 1, extra, 0);
            if (extra_length > 0) {
                length += extra_length;
            }
        }
        const int written = uart_write_bytes(destination, buffer, length);
        if (written > 0) {
            add_passthrough_bytes(counter, route->to_servo ? written : length);
        }
        feed_sniff_decoder(&decoder, buffer, length,
                           route->to_servo ? SniffSource::Host : SniffSource::Servo);
    }

    xEventGroupSetBits(passthrough_events, route->done_bit);
    vTaskDelete(nullptr);
}

static void snoop_task(void *)
{
    uint8_t buffer[PASSTHROUGH_CHUNK_SIZE];
    SCSPacketDecoder decoder;

    // Receive only: nothing in snoop mode ever writes to the servo UART.
    while (!passthrough_stop_requested) {
        int length = uart_read_bytes(board::SERVO_UART_PORT, buffer, 1,
                                     pdMS_TO_TICKS(PASSTHROUGH_READ_TIMEOUT_MS));
        if (length <= 0) {
            continue;
        }
        size_t buffered = 0;
        if (uart_get_buffered_data_len(board::SERVO_UART_PORT, &buffered) == ESP_OK && buffered > 0) {
            const size_t extra = std::min(buffered, sizeof(buffer) - 1);
            const int extra_length = uart_read_bytes(board::SERVO_UART_PORT, buffer + 1, extra, 0);
            if (extra_length > 0) {
                length += extra_length;
            }
        }
        add_passthrough_bytes(&passthrough_rx_byte_count, length);
        feed_sniff_decoder(&decoder, buffer, length, SniffSource::Bus);
    }

    xEventGroupSetBits(passthrough_events, SNOOP_DONE);
    vTaskDelete(nullptr);
}

/* Baud changes only reconfigure this board's UART and never transmit, so they
 * are allowed in normal and snoop mode. Passthrough fixed the console rate when
 * it started, so the bus rate must not change underneath it. */
static bool passthrough_forwarding_locked(void)
{
    return (passthrough_running_tasks &
            (PASSTHROUGH_TO_SERVO_DONE | PASSTHROUGH_TO_HOST_DONE)) != 0;
}

static void discard_snooped_input_locked(void)
{
    if (bus_claimed) {
        // Bytes received around the rate switch are garbage; the decoders resync.
        uart_flush_input(board::SERVO_UART_PORT);
    }
}

static esp_err_t stop_passthrough_tasks(void)
{
    if (passthrough_running_tasks == 0) {
        return ESP_OK;
    }
    passthrough_stop_requested = true;
    const EventBits_t finished = xEventGroupWaitBits(
        passthrough_events, passthrough_running_tasks, pdTRUE, pdTRUE,
        pdMS_TO_TICKS(PASSTHROUGH_STOP_TIMEOUT_MS));
    if ((finished & passthrough_running_tasks) != passthrough_running_tasks) {
        ESP_LOGE(TAG, "Passthrough or snoop tasks did not stop");
        return ESP_ERR_TIMEOUT;
    }
    passthrough_running_tasks = 0;
    passthrough_host_port = UART_NUM_MAX;
    return ESP_OK;
}

static esp_err_t read_eeprom_registers_locked(uint8_t servo_id,
                                               EepromRegisterArray *registers)
{
    uint8_t addresses[SMS_STS_EPROM_REGISTER_COUNT] = {};
    uint8_t values[SMS_STS_EPROM_REGISTER_COUNT] = {};
    if (bus.ReadEprom(servo_id, addresses, values) != SMS_STS_EPROM_REGISTER_COUNT) {
        ESP_LOGW(TAG, "EEPROM register read failed for servo %u (protocol error %u)",
                 static_cast<unsigned>(servo_id),
                 static_cast<unsigned>(bus.getLastError()));
        return ESP_FAIL;
    }

    for (size_t i = 0; i < SMS_STS_EPROM_REGISTER_COUNT; i++) {
        (*registers)[i] = {addresses[i], values[i]};
    }
    return ESP_OK;
}

static bool get_eeprom_register_value(const EepromRegisterArray &registers,
                                      uint8_t address,
                                      uint8_t *value)
{
    for (const EepromRegisterValue &reg : registers) {
        if (reg.address == address) {
            *value = reg.value;
            return true;
        }
    }
    return false;
}

static bool get_eeprom_register_word(const EepromRegisterArray &registers,
                                     uint8_t address,
                                     uint16_t *value)
{
    uint8_t low = 0;
    uint8_t high = 0;
    if (!get_eeprom_register_value(registers, address, &low) ||
        !get_eeprom_register_value(registers, static_cast<uint8_t>(address + 1), &high)) {
        return false;
    }
    *value = static_cast<uint16_t>(low) | (static_cast<uint16_t>(high) << 8);
    return true;
}

static void set_eeprom_register_value(EepromRegisterArray *registers,
                                      uint8_t address,
                                      uint8_t value)
{
    for (EepromRegisterValue &reg : *registers) {
        if (reg.address == address) {
            reg.value = value;
            return;
        }
    }
}

static void set_eeprom_register_word(EepromRegisterArray *registers,
                                     uint8_t address,
                                     uint16_t value)
{
    set_eeprom_register_value(registers, address, static_cast<uint8_t>(value & 0xff));
    set_eeprom_register_value(registers, static_cast<uint8_t>(address + 1),
                              static_cast<uint8_t>(value >> 8));
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(bool start_claimed)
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
    ESP_RETURN_ON_ERROR(telemetry_history::init(), TAG, "Telemetry history init failed");
    ESP_RETURN_ON_ERROR(packet_log::init(), TAG, "Packet log init failed");
    passthrough_events = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(passthrough_events, ESP_ERR_NO_MEM, TAG,
                        "Failed to create passthrough event group");
    sniff_queue = xQueueCreate(SNIFF_QUEUE_LENGTH, sizeof(SniffPacket));
    ESP_RETURN_ON_FALSE(sniff_queue, ESP_ERR_NO_MEM, TAG, "Failed to create sniff queue");

    bus.attach(board::SERVO_UART_PORT);
    bus.syncReadRxBuff = nullptr;
    bus.syncReadBegin(static_cast<uint8_t>(MAX_DETECTED_SERVOS),
                      SERVO_STATUS_READ_LENGTH, telemetry_idle_interval_ms);
    ESP_RETURN_ON_FALSE(bus.syncReadRxBuff, ESP_ERR_NO_MEM, TAG,
                        "Failed to allocate servo sync-read buffer");
    // Must be set before the telemetry task starts so the boot scan never runs.
    bus_claimed = start_claimed;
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
    if (passthrough_forwarding_locked()) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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
        discard_snooped_input_locked();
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
    if (passthrough_forwarding_locked()) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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
        discard_snooped_input_locked();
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
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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
        uint8_t mode = 0;
        if (bus.Read(result.id, SMS_STS_MODE, &mode, sizeof(mode)) == sizeof(mode)) {
            result.mode = mode;
            result.mode_valid = true;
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

esp_err_t set_torque_enabled(uint8_t servo_id, bool enabled)
{
    ESP_RETURN_ON_FALSE(servo_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Invalid servo ID for torque control");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
    size_t state_index = detected_servo_count;
    for (size_t i = 0; i < detected_servo_count; i++) {
        if (detected_servos[i].id == servo_id) {
            state_index = i;
            break;
        }
    }
    if (state_index == detected_servo_count) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_FOUND;
    }

    if (bus.EnableTorque(servo_id, enabled ? 1 : 0) != 1) {
        xSemaphoreGive(bus_mutex);
        return ESP_FAIL;
    }
    detected_servos[state_index].torque_enabled = enabled;
    xSemaphoreGive(bus_mutex);

    publish_telemetry_update();
    request_telemetry_poll();
    return ESP_OK;
}

esp_err_t disable_all_torque(void)
{
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
    // Servos never answer the broadcast ID, so the write cannot be acknowledged.
    bus.EnableTorque(SERVO_BROADCAST_ID, 0);
    for (size_t i = 0; i < detected_servo_count; i++) {
        detected_servos[i].torque_enabled = false;
    }
    xSemaphoreGive(bus_mutex);

    ESP_LOGW(TAG, "Torque disabled on all servos");
    publish_telemetry_update();
    request_telemetry_poll();
    return ESP_OK;
}

esp_err_t write_position(uint8_t servo_id, uint16_t position, uint16_t speed,
                         uint8_t acceleration)
{
    ESP_RETURN_ON_FALSE(servo_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Invalid servo ID for position command");
    ESP_RETURN_ON_FALSE(position <= MAX_GOAL_POSITION, ESP_ERR_INVALID_ARG, TAG,
                        "Goal position is out of range");
    ESP_RETURN_ON_FALSE(speed <= MAX_GOAL_SPEED, ESP_ERR_INVALID_ARG, TAG,
                        "Goal speed is out of range");
    ESP_RETURN_ON_FALSE(acceleration <= MAX_GOAL_ACCELERATION, ESP_ERR_INVALID_ARG,
                        TAG, "Goal acceleration is out of range");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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

    uint8_t mode = 0;
    if (bus.Read(servo_id, SMS_STS_MODE, &mode, sizeof(mode)) != sizeof(mode)) {
        xSemaphoreGive(bus_mutex);
        return ESP_FAIL;
    }
    if (mode != 0) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const int result = bus.WritePosEx(
        servo_id, static_cast<int16_t>(position), speed, acceleration);
    xSemaphoreGive(bus_mutex);
    if (result != 1) {
        return ESP_FAIL;
    }

    request_telemetry_poll();
    return ESP_OK;
}

esp_err_t write_motor_speed(uint8_t servo_id, int16_t speed)
{
    ESP_RETURN_ON_FALSE(servo_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Invalid servo ID for motor speed command");
    ESP_RETURN_ON_FALSE(speed >= -MAX_MOTOR_SPEED && speed <= MAX_MOTOR_SPEED,
                        ESP_ERR_INVALID_ARG, TAG, "Motor speed is out of range");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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

    uint8_t mode = 0;
    if (bus.Read(servo_id, SMS_STS_MODE, &mode, sizeof(mode)) != sizeof(mode)) {
        xSemaphoreGive(bus_mutex);
        return ESP_FAIL;
    }
    if (mode != 1 && mode != 2) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const int32_t magnitude = speed < 0 ? -static_cast<int32_t>(speed) : speed;
    const int32_t minimum_speed = mode == 1 ? MIN_CONSTANT_SPEED : MIN_PWM_SPEED;
    const int32_t maximum_speed = mode == 1 ? MAX_MOTOR_SPEED : MAX_PWM_SPEED;
    if (speed != 0 && (magnitude < minimum_speed || magnitude > maximum_speed)) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_ARG;
    }

    int result = 0;
    if (mode == 1) {
        result = bus.WriteSpe(servo_id, speed);
    } else {
        uint16_t goal_time = static_cast<uint16_t>(magnitude);
        if (speed < 0) {
            goal_time |= static_cast<uint16_t>(1U << 15);
        }
        result = bus.writeWord(servo_id, SMS_STS_GOAL_TIME_L, goal_time);
    }
    xSemaphoreGive(bus_mutex);
    if (result != 1) {
        return ESP_FAIL;
    }

    request_telemetry_poll();
    return ESP_OK;
}

esp_err_t write_step(uint8_t servo_id, int16_t step_count, uint16_t speed,
                     uint8_t acceleration)
{
    ESP_RETURN_ON_FALSE(servo_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Invalid servo ID for step command");
    ESP_RETURN_ON_FALSE(step_count >= -MAX_STEP_COUNT && step_count <= MAX_STEP_COUNT,
                        ESP_ERR_INVALID_ARG, TAG, "Step count is out of range");
    ESP_RETURN_ON_FALSE(speed <= MAX_GOAL_SPEED, ESP_ERR_INVALID_ARG, TAG,
                        "Step speed is out of range");
    ESP_RETURN_ON_FALSE(acceleration <= MAX_GOAL_ACCELERATION, ESP_ERR_INVALID_ARG,
                        TAG, "Step acceleration is out of range");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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

    uint8_t mode = 0;
    if (bus.Read(servo_id, SMS_STS_MODE, &mode, sizeof(mode)) != sizeof(mode)) {
        xSemaphoreGive(bus_mutex);
        return ESP_FAIL;
    }
    if (mode != 3) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t angle_limits[4] = {};
    if (bus.Read(servo_id, SMS_STS_MIN_ANGLE_LIMIT_L, angle_limits,
                 sizeof(angle_limits)) != static_cast<int>(sizeof(angle_limits))) {
        xSemaphoreGive(bus_mutex);
        return ESP_FAIL;
    }
    if (angle_limits[0] != 0 || angle_limits[1] != 0 ||
        angle_limits[2] != 0 || angle_limits[3] != 0) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const int result =
        bus.WritePosEx(servo_id, step_count, speed, acceleration);
    xSemaphoreGive(bus_mutex);
    if (result != 1) {
        return ESP_FAIL;
    }

    request_telemetry_poll();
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
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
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

    const esp_err_t err = read_eeprom_registers_locked(servo_id, registers);
    xSemaphoreGive(bus_mutex);
    return err;
}

esp_err_t update_configuration(uint8_t servo_id,
                               const ServoConfigurationUpdate &update,
                               ServoConfigurationResult *result)
{
    ESP_RETURN_ON_FALSE(result, ESP_ERR_INVALID_ARG, TAG,
                        "Servo configuration result is null");
    ESP_RETURN_ON_FALSE(servo_id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Invalid servo ID for configuration update");
    ESP_RETURN_ON_FALSE(!update.set_id || update.id <= MAX_ID, ESP_ERR_INVALID_ARG, TAG,
                        "Configured servo ID is out of range");
    ESP_RETURN_ON_FALSE(!update.set_baud_rate ||
                            update.baud_rate_code < SERVO_EEPROM_BAUD_RATE_COUNT,
                        ESP_ERR_INVALID_ARG, TAG, "Servo EEPROM baud rate code is unsupported");
    ESP_RETURN_ON_FALSE(!update.set_min_angle_limit || update.min_angle_limit <= 4095,
                        ESP_ERR_INVALID_ARG, TAG, "Minimum angle limit is out of range");
    ESP_RETURN_ON_FALSE(!update.set_max_angle_limit || update.max_angle_limit <= 4095,
                        ESP_ERR_INVALID_ARG, TAG, "Maximum angle limit is out of range");
    ESP_RETURN_ON_FALSE(!update.set_max_torque || update.max_torque <= 1000,
                        ESP_ERR_INVALID_ARG, TAG, "Maximum torque is out of range");
    ESP_RETURN_ON_FALSE(!update.set_position_offset ||
                            update.position_offset <= MAX_POSITION_OFFSET,
                        ESP_ERR_INVALID_ARG, TAG, "Position offset is out of range");
    ESP_RETURN_ON_FALSE(!update.set_mode || update.mode <= MAX_SERVO_MODE,
                        ESP_ERR_INVALID_ARG, TAG, "Servo mode is out of range");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    *result = {};
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }

    size_t servo_index = detected_servo_count;
    for (size_t i = 0; i < detected_servo_count; i++) {
        if (detected_servos[i].id == servo_id) {
            servo_index = i;
            break;
        }
    }
    if (servo_index == detected_servo_count) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_FOUND;
    }

    EepromRegisterArray current_registers{};
    esp_err_t err = read_eeprom_registers_locked(servo_id, &current_registers);
    if (err != ESP_OK) {
        xSemaphoreGive(bus_mutex);
        return err;
    }

    uint8_t current_id = 0;
    uint8_t current_baud_code = 0;
    uint8_t current_p = 0;
    uint8_t current_i = 0;
    uint8_t current_d = 0;
    uint16_t current_min_angle = 0;
    uint16_t current_max_angle = 0;
    uint16_t current_max_torque = 0;
    uint16_t current_position_offset = 0;
    uint8_t current_mode = 0;
    const bool configuration_found =
        get_eeprom_register_value(current_registers, SMS_STS_ID, &current_id) &&
        get_eeprom_register_value(current_registers, SMS_STS_BAUD_RATE, &current_baud_code) &&
        get_eeprom_register_word(current_registers, SMS_STS_MIN_ANGLE_LIMIT_L, &current_min_angle) &&
        get_eeprom_register_word(current_registers, SMS_STS_MAX_ANGLE_LIMIT_L, &current_max_angle) &&
        get_eeprom_register_word(current_registers, SMS_STS_MAX_TORQUE_L, &current_max_torque) &&
        get_eeprom_register_value(current_registers, SMS_STS_P_COEF, &current_p) &&
        get_eeprom_register_value(current_registers, SMS_STS_D_COEF, &current_d) &&
        get_eeprom_register_value(current_registers, SMS_STS_I_COEF, &current_i) &&
        get_eeprom_register_word(current_registers, SMS_STS_OFS_L, &current_position_offset) &&
        get_eeprom_register_value(current_registers, SMS_STS_MODE, &current_mode);
    if (!configuration_found || current_id != servo_id) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const uint8_t next_id = update.set_id ? update.id : current_id;
    const uint8_t next_baud_code =
        update.set_baud_rate ? update.baud_rate_code : current_baud_code;
    const uint16_t next_min_angle =
        update.set_min_angle_limit ? update.min_angle_limit : current_min_angle;
    const uint16_t next_max_angle =
        update.set_max_angle_limit ? update.max_angle_limit : current_max_angle;
    if (next_min_angle > next_max_angle) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_ARG;
    }

    const bool id_changed = next_id != current_id;
    const bool baud_changed = next_baud_code != current_baud_code;
    const bool min_angle_changed = next_min_angle != current_min_angle;
    const bool max_angle_changed = next_max_angle != current_max_angle;
    const bool p_changed = update.set_p_coefficient && update.p_coefficient != current_p;
    const bool i_changed = update.set_i_coefficient && update.i_coefficient != current_i;
    const bool d_changed = update.set_d_coefficient && update.d_coefficient != current_d;
    const bool max_torque_changed =
        update.set_max_torque && update.max_torque != current_max_torque;
    const bool position_offset_changed =
        update.set_position_offset && update.position_offset != current_position_offset;
    const uint8_t next_mode = update.set_mode ? update.mode : current_mode;
    const bool mode_changed = next_mode != current_mode;
    const size_t requested_change_count =
        static_cast<size_t>(id_changed) + static_cast<size_t>(baud_changed) +
        static_cast<size_t>(min_angle_changed) + static_cast<size_t>(max_angle_changed) +
        static_cast<size_t>(p_changed) + static_cast<size_t>(i_changed) +
        static_cast<size_t>(d_changed) + static_cast<size_t>(max_torque_changed) +
        static_cast<size_t>(position_offset_changed) + static_cast<size_t>(mode_changed);
    result->servo_id = current_id;
    result->baud_rate_code = current_baud_code;
    result->registers = current_registers;
    if (requested_change_count == 0) {
        xSemaphoreGive(bus_mutex);
        return ESP_OK;
    }

    if ((id_changed || baud_changed) && detected_servo_count != 1) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t torque_value = 0;
    uint8_t moving_value = 0;
    if (bus.Read(servo_id, SMS_STS_TORQUE_ENABLE, &torque_value, 1) != 1 ||
        bus.Read(servo_id, SMS_STS_MOVING, &moving_value, 1) != 1) {
        xSemaphoreGive(bus_mutex);
        return ESP_FAIL;
    }
    if (moving_value != 0 || torque_value > 1) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const uint32_t previous_baud_rate = configured_baud_rate;
    const bool previous_baud_rate_saved = baud_rate_saved_in_nvs;
    const uint32_t next_baud_rate =
        baud_changed ? SMS_STS_Ex::BaudRateCodes[next_baud_code] : configured_baud_rate;
    bool baud_rate_storage_prepared = false;
    if (baud_changed) {
        err = save_baud_rate(next_baud_rate);
        if (err != ESP_OK) {
            xSemaphoreGive(bus_mutex);
            return err;
        }
        baud_rate_storage_prepared = true;
    }

    bool eeprom_may_be_unlocked = false;
    bool torque_disabled = torque_value == 0;
    uint8_t active_id = current_id;
    esp_err_t operation_err = ESP_OK;
    detected_servos[servo_index].mode_valid = false;
    if (!torque_disabled) {
        if (bus.EnableTorque(active_id, 0) == 1) {
            torque_disabled = true;
        } else {
            operation_err = ESP_FAIL;
        }
    }
    if (operation_err == ESP_OK) {
        eeprom_may_be_unlocked = true;
        if (bus.UnlockEpromVerified(active_id) != 1) {
            operation_err = ESP_FAIL;
        }
    }

    const auto write_byte = [&](uint8_t address, uint8_t value, bool changed) {
        if (operation_err != ESP_OK || !changed) return;
        if (bus.writeByteVerified(active_id, address, value) != 1) {
            operation_err = ESP_FAIL;
            return;
        }
        set_eeprom_register_value(&result->registers, address, value);
        result->changed_field_count++;
    };
    const auto write_word = [&](uint8_t address, uint16_t value, bool changed) {
        if (operation_err != ESP_OK || !changed) return;
        if (bus.writeWordVerified(active_id, address, value) != 1) {
            operation_err = ESP_FAIL;
            return;
        }
        set_eeprom_register_word(&result->registers, address, value);
        result->changed_field_count++;
    };

    write_word(SMS_STS_MIN_ANGLE_LIMIT_L, next_min_angle, min_angle_changed);
    write_word(SMS_STS_MAX_ANGLE_LIMIT_L, next_max_angle, max_angle_changed);
    write_word(SMS_STS_MAX_TORQUE_L, update.max_torque, max_torque_changed);
    write_byte(SMS_STS_P_COEF, update.p_coefficient, p_changed);
    write_byte(SMS_STS_D_COEF, update.d_coefficient, d_changed);
    write_byte(SMS_STS_I_COEF, update.i_coefficient, i_changed);
    write_word(SMS_STS_OFS_L, update.position_offset, position_offset_changed);
    write_byte(SMS_STS_MODE, next_mode, mode_changed);

    if (operation_err == ESP_OK && id_changed) {
        if (bus.writeByte(active_id, SMS_STS_ID, next_id) == 1 || bus.waitResponsive(next_id) == 1) {
            active_id = next_id;
            detected_servos[servo_index].id = active_id;
            set_eeprom_register_value(&result->registers, SMS_STS_ID, active_id);
            result->servo_id = active_id;
            result->changed_field_count++;
            result->identity_changed = true;
        } else {
            operation_err = ESP_FAIL;
        }
    }

    bool baud_register_written = false;
    if (operation_err == ESP_OK && baud_changed) {
        if (bus.writeByte(active_id, SMS_STS_BAUD_RATE, next_baud_code) != 1) {
            operation_err = ESP_FAIL;
        } else {
            baud_register_written = true;
            set_eeprom_register_value(&result->registers, SMS_STS_BAUD_RATE, next_baud_code);
            result->baud_rate_code = next_baud_code;
            result->changed_field_count++;
            result->identity_changed = true;
            err = uart_set_baudrate(board::SERVO_UART_PORT, next_baud_rate);
            if (err == ESP_OK) {
                configured_baud_rate = next_baud_rate;
                baud_rate_saved_in_nvs = true;
                reset_bus_metrics_baseline_locked();
            } else {
                ESP_LOGE(TAG, "Servo baud rate changed but controller UART update failed: %s",
                         esp_err_to_name(err));
                operation_err = err;
            }
        }
    }

    if (baud_rate_storage_prepared && !baud_register_written) {
        const esp_err_t restore_err = previous_baud_rate_saved
            ? save_baud_rate(previous_baud_rate)
            : clear_saved_baud_rate();
        if (restore_err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to restore saved controller baud rate: %s",
                     esp_err_to_name(restore_err));
            if (operation_err == ESP_OK) operation_err = restore_err;
        }
    }

    if (eeprom_may_be_unlocked && bus.LockEpromVerified(active_id) != 1) {
        if (operation_err == ESP_OK) operation_err = ESP_FAIL;
    }

    detected_servos[servo_index].torque_enabled = !torque_disabled;
    detected_servos[servo_index].telemetry_valid = false;
    result->servo_id = active_id;
    if (operation_err == ESP_OK) {
        EepromRegisterArray verified_registers{};
        err = read_eeprom_registers_locked(active_id, &verified_registers);
        if (err == ESP_OK) {
            result->registers = verified_registers;
            get_eeprom_register_value(verified_registers, SMS_STS_BAUD_RATE,
                                      &result->baud_rate_code);
            if (get_eeprom_register_value(verified_registers, SMS_STS_MODE,
                                          &detected_servos[servo_index].mode)) {
                detected_servos[servo_index].mode_valid = true;
            } else {
                operation_err = ESP_ERR_INVALID_STATE;
            }
        } else {
            operation_err = err;
        }
    }

    const bool rescan_required = result->identity_changed;
    xSemaphoreGive(bus_mutex);

    if (rescan_required) {
        const esp_err_t rescan_err = request_rescan();
        if (rescan_err != ESP_OK && operation_err == ESP_OK) {
            operation_err = rescan_err;
        }
    } else {
        publish_telemetry_update();
    }

    if (operation_err != ESP_OK) {
        ESP_LOGE(TAG, "Servo %u configuration update failed: %s",
                 static_cast<unsigned>(servo_id), esp_err_to_name(operation_err));
    }
    return operation_err;
}

enum class SetupPing { None, One, Multiple };

/* Must hold bus_mutex. Every servo answers a broadcast ping; replies either
 * collide (bad checksum) or arrive back to back, so anything beyond one clean
 * reply means more than one servo is connected. */
static SetupPing setup_ping_locked(uint32_t baud_rate, SetupServoInfo *info)
{
    if (uart_set_baudrate(board::SERVO_UART_PORT, baud_rate) != ESP_OK) {
        return SetupPing::None;
    }
    uart_flush_input(board::SERVO_UART_PORT);
    for (int attempt = 0; attempt < 2; attempt++) {
        const int id = bus.Ping(SERVO_BROADCAST_ID);
        // Allow a second reply (6 bytes) to arrive even at the slowest rate.
        vTaskDelay(pdMS_TO_TICKS(3));
        size_t trailing = 0;
        uart_get_buffered_data_len(board::SERVO_UART_PORT, &trailing);
        if (trailing > 0 || (id < 0 && bus.getLastError() != ERR_NO_REPLY)) {
            uart_flush_input(board::SERVO_UART_PORT);
            return SetupPing::Multiple;
        }
        if (id >= 0 && id <= MAX_ID) {
            *info = {};
            info->id = static_cast<uint8_t>(id);
            uint8_t model[2] = {};
            if (bus.Read(info->id, SMS_STS_MODEL_L, model, sizeof(model)) == sizeof(model)) {
                info->model_l = model[0];
                info->model_h = model[1];
                info->model_valid = true;
            }
            return SetupPing::One;
        }
    }
    return SetupPing::None;
}

static void setup_restore_baud_locked(void)
{
    uart_set_baudrate(board::SERVO_UART_PORT, configured_baud_rate);
    uart_flush_input(board::SERVO_UART_PORT);
    reset_bus_metrics_baseline_locked();
}

esp_err_t setup_find_servo(bool all_baud_rates, SetupServoInfo *info)
{
    ESP_RETURN_ON_FALSE(info, ESP_ERR_INVALID_ARG, TAG, "Setup info output is null");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
    size_t found_count = 0;
    for (size_t code = 0; code < SERVO_EEPROM_BAUD_RATE_COUNT; code++) {
        const uint32_t rate = SMS_STS_Ex::BaudRateCodes[code];
        if (!all_baud_rates && rate != configured_baud_rate) {
            continue;
        }
        SetupServoInfo candidate{};
        const SetupPing ping = setup_ping_locked(rate, &candidate);
        if (ping == SetupPing::Multiple) {
            found_count = 2;
            break;
        }
        if (ping == SetupPing::One) {
            candidate.baud_rate_code = static_cast<uint8_t>(code);
            *info = candidate;
            found_count++;
        }
    }
    setup_restore_baud_locked();
    xSemaphoreGive(bus_mutex);

    if (found_count == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    return found_count == 1 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t setup_apply(uint8_t id, uint8_t baud_rate_code, uint8_t new_id,
                      uint8_t new_baud_rate_code, SetupServoInfo *result)
{
    ESP_RETURN_ON_FALSE(result, ESP_ERR_INVALID_ARG, TAG, "Setup result output is null");
    ESP_RETURN_ON_FALSE(id <= MAX_ID && new_id <= MAX_ID &&
                            baud_rate_code < SERVO_EEPROM_BAUD_RATE_COUNT &&
                            new_baud_rate_code < SERVO_EEPROM_BAUD_RATE_COUNT,
                        ESP_ERR_INVALID_ARG, TAG, "Invalid setup values");
    ESP_RETURN_ON_FALSE(bus_mutex, ESP_ERR_INVALID_STATE, TAG, "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_NOT_ALLOWED;
    }
    if (detected_servo_count > 1) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    // Re-identify first so a swapped or added servo is never renumbered by mistake.
    SetupServoInfo present{};
    const SetupPing ping = setup_ping_locked(SMS_STS_Ex::BaudRateCodes[baud_rate_code], &present);
    if (ping != SetupPing::One || present.id != id) {
        setup_restore_baud_locked();
        xSemaphoreGive(bus_mutex);
        return ping == SetupPing::Multiple ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = ESP_OK;
    uint8_t active_id = id;
    bool eeprom_unlocked = false;
    if (bus.EnableTorque(active_id, 0) != 1 || bus.UnlockEpromVerified(active_id) != 1) {
        err = ESP_FAIL;
    } else {
        eeprom_unlocked = true;
    }
    if (err == ESP_OK && new_id != id) {
        if (bus.writeByte(active_id, SMS_STS_ID, new_id) == 1 || bus.waitResponsive(new_id) == 1) {
            active_id = new_id;
        } else {
            err = ESP_FAIL;
        }
    }
    uint32_t active_rate = SMS_STS_Ex::BaudRateCodes[baud_rate_code];
    if (err == ESP_OK && new_baud_rate_code != baud_rate_code) {
        // The servo switches rate right after acknowledging, so the reply may be lost.
        bus.writeByte(active_id, SMS_STS_BAUD_RATE, new_baud_rate_code);
        active_rate = SMS_STS_Ex::BaudRateCodes[new_baud_rate_code];
        uart_set_baudrate(board::SERVO_UART_PORT, active_rate);
        uart_flush_input(board::SERVO_UART_PORT);
        if (bus.waitResponsive(active_id) != 1) {
            err = ESP_FAIL;
        }
    }
    if (eeprom_unlocked && bus.LockEpromVerified(active_id) != 1 && err == ESP_OK) {
        err = ESP_FAIL;
    }

    if (err == ESP_OK) {
        uint8_t id_value = 0;
        uint8_t baud_value = 0;
        if (bus.Read(active_id, SMS_STS_ID, &id_value, 1) != 1 ||
            bus.Read(active_id, SMS_STS_BAUD_RATE, &baud_value, 1) != 1 ||
            id_value != new_id || baud_value != new_baud_rate_code) {
            err = ESP_ERR_INVALID_RESPONSE;
        }
    }
    if (err == ESP_OK) {
        *result = present;
        result->id = new_id;
        result->baud_rate_code = new_baud_rate_code;
    }
    setup_restore_baud_locked();
    xSemaphoreGive(bus_mutex);

    ESP_LOGI(TAG, "Setup servo %u @%u -> %u @%u: %s", id, baud_rate_code, new_id,
             new_baud_rate_code, esp_err_to_name(err));
    request_rescan();
    return err;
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
    if (bus_claimed) {
        return ESP_ERR_NOT_ALLOWED;
    }
    xTaskNotify(telemetry_task_handle, TELEMETRY_TASK_NOTIFY_RESCAN, eSetBits);
    return ESP_OK;
}

esp_err_t claim_bus(uint32_t *baud_rate)
{
    ESP_RETURN_ON_FALSE(baud_rate, ESP_ERR_INVALID_ARG, TAG, "Bus baud output is null");
    ESP_RETURN_ON_FALSE(bus_mutex && passthrough_events && sniff_queue, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    // Holding the mutex guarantees no telemetry or command transaction is in flight.
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (bus_claimed && passthrough_running_tasks != 0) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    bus_claimed = true;
    // Keep known servos listed; their values stay unknown until the PC reads them.
    for (size_t i = 0; i < detected_servo_count; i++) {
        ServoState &state = detected_servos[i];
        state.telemetry_valid = false;
        state.sniffed = true;
        state.sniffed_fields = 0;
        state.sniffed_seen_at_ms = 0;
        state.sniffed_field_at_ms = {};
    }
    xQueueReset(sniff_queue);
    sniff_matcher.reset();
    awaited_replies.active = false;
    last_bus_request = {};
    sniff_dropped_count.store(0, std::memory_order_relaxed);
    *baud_rate = configured_baud_rate;
    uart_wait_tx_done(board::SERVO_UART_PORT, pdMS_TO_TICKS(PASSTHROUGH_STOP_TIMEOUT_MS));
    uart_flush_input(board::SERVO_UART_PORT);
    reset_bus_metrics_baseline_locked();
    xSemaphoreGive(bus_mutex);

    request_telemetry_poll();
    ESP_LOGI(TAG, "Servo bus claimed at %" PRIu32 " baud", *baud_rate);
    return ESP_OK;
}

esp_err_t start_passthrough_forwarding(uart_port_t host_port)
{
    ESP_RETURN_ON_FALSE(host_port < UART_NUM_MAX && host_port != board::SERVO_UART_PORT,
                        ESP_ERR_INVALID_ARG, TAG, "Invalid passthrough host UART");
    ESP_RETURN_ON_FALSE(uart_is_driver_installed(host_port), ESP_ERR_INVALID_STATE, TAG,
                        "Passthrough host UART driver not installed");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (!bus_claimed || passthrough_running_tasks != 0) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    passthrough_host_port = host_port;
    passthrough_stop_requested = false;
    // Each passthrough or snoop session starts with an empty packet log.
    packet_log::clear();
    xEventGroupClearBits(passthrough_events, PASSTHROUGH_TO_SERVO_DONE | PASSTHROUGH_TO_HOST_DONE);

    esp_err_t err = ESP_OK;
    if (xTaskCreate(passthrough_task, "pt_to_servo", PASSTHROUGH_TASK_STACK_SIZE,
                    const_cast<PassthroughRoute *>(&PASSTHROUGH_TO_SERVO_ROUTE),
                    PASSTHROUGH_TASK_PRIORITY, nullptr) == pdPASS) {
        passthrough_running_tasks |= PASSTHROUGH_TO_SERVO_DONE;
    } else {
        err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK) {
        if (xTaskCreate(passthrough_task, "pt_to_host", PASSTHROUGH_TASK_STACK_SIZE,
                        const_cast<PassthroughRoute *>(&PASSTHROUGH_TO_HOST_ROUTE),
                        PASSTHROUGH_TASK_PRIORITY, nullptr) == pdPASS) {
            passthrough_running_tasks |= PASSTHROUGH_TO_HOST_DONE;
        } else {
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        stop_passthrough_tasks();
    }
    xSemaphoreGive(bus_mutex);
    return err;
}

esp_err_t start_snooping(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (!bus_claimed || passthrough_running_tasks != 0) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    passthrough_stop_requested = false;
    packet_log::clear();
    xEventGroupClearBits(passthrough_events, SNOOP_DONE);
    uart_flush_input(board::SERVO_UART_PORT);
    esp_err_t err = ESP_OK;
    if (xTaskCreate(snoop_task, "bus_snoop", PASSTHROUGH_TASK_STACK_SIZE, nullptr,
                    PASSTHROUGH_TASK_PRIORITY, nullptr) == pdPASS) {
        passthrough_running_tasks |= SNOOP_DONE;
    } else {
        err = ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(bus_mutex);
    return err;
}

esp_err_t stop_bus_tasks(void)
{
    ESP_RETURN_ON_FALSE(bus_mutex && passthrough_events, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (!bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = stop_passthrough_tasks();
    if (err == ESP_OK) {
        uart_wait_tx_done(board::SERVO_UART_PORT, pdMS_TO_TICKS(PASSTHROUGH_STOP_TIMEOUT_MS));
        uart_flush_input(board::SERVO_UART_PORT);
    }
    xSemaphoreGive(bus_mutex);
    return err;
}

esp_err_t release_bus(void)
{
    ESP_RETURN_ON_FALSE(bus_mutex && passthrough_events, ESP_ERR_INVALID_STATE, TAG,
                        "Servo bus not initialized");

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    if (!bus_claimed) {
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = stop_passthrough_tasks();
    if (err != ESP_OK) {
        xSemaphoreGive(bus_mutex);
        return err;
    }
    uart_wait_tx_done(board::SERVO_UART_PORT, pdMS_TO_TICKS(PASSTHROUGH_STOP_TIMEOUT_MS));
    uart_flush_input(board::SERVO_UART_PORT);
    reset_bus_metrics_baseline_locked();
    bus_claimed = false;
    for (size_t i = 0; i < detected_servo_count; i++) {
        detected_servos[i].sniffed = false;
        detected_servos[i].telemetry_valid = false;
    }
    xSemaphoreGive(bus_mutex);

    // Another controller may have changed IDs or settings while it owned the bus.
    xTaskNotify(telemetry_task_handle, TELEMETRY_TASK_NOTIFY_RESCAN, eSetBits);
    ESP_LOGI(TAG, "Servo bus released");
    return ESP_OK;
}

bool is_bus_claimed(void)
{
    return bus_claimed;
}

}
