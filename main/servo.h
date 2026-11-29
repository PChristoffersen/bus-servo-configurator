#pragma once

#include "sdkconfig.h"

#include <array>
#include <esp_err.h>
#include <hal/uart_types.h>
#include <stddef.h>
#include <stdint.h>

namespace servo {

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

constexpr uint8_t MIN_ID { 0 };
constexpr uint8_t MAX_ID { 253 };
inline constexpr uint16_t MAX_POSITION_OFFSET = 4095;
inline constexpr size_t MAX_DETECTED_SERVOS = CONFIG_SERVO_MAX_DETECTED_SERVOS;
inline constexpr uint32_t MIN_TELEMETRY_POLL_INTERVAL_MS = 20;
inline constexpr uint32_t MAX_TELEMETRY_POLL_INTERVAL_MS = 60000;
inline constexpr uint8_t MAX_SERVO_MODE = 3;
inline constexpr uint16_t MAX_GOAL_POSITION = 4095;
inline constexpr uint16_t MAX_GOAL_SPEED = 4095;
inline constexpr uint8_t MAX_GOAL_ACCELERATION = 254;
inline constexpr int16_t MIN_CONSTANT_SPEED = 10;
inline constexpr int16_t MAX_MOTOR_SPEED = 9999;
inline constexpr int16_t MIN_PWM_SPEED = 50;
inline constexpr int16_t MAX_PWM_SPEED = 1000;
inline constexpr int16_t MAX_STEP_COUNT = 32767;
inline constexpr uint8_t RAM_REGISTER_START_ADDRESS = 0x28;
inline constexpr uint8_t RAM_REGISTER_END_ADDRESS = 0x46;
inline constexpr size_t RAM_REGISTER_COUNT =
    RAM_REGISTER_END_ADDRESS - RAM_REGISTER_START_ADDRESS + 1;
inline constexpr size_t EEPROM_REGISTER_COUNT = 36;
inline constexpr size_t SERVO_EEPROM_BAUD_RATE_COUNT = 8;
inline constexpr uint32_t BAUD_RATES[] {
    1000000, 500000, 250000, 128000, 115200, 76800,
    57600, 38400, 19200, 14400, 9600, 4800
};

/* Telemetry fields that can be learned from observed traffic in passthrough or snoop mode. */
enum SniffedField : uint8_t {
    SNIFFED_TORQUE_ENABLED,
    SNIFFED_POSITION,
    SNIFFED_SPEED,
    SNIFFED_LOAD,
    SNIFFED_VOLTAGE,
    SNIFFED_TEMPERATURE,
    SNIFFED_MOVING,
    SNIFFED_CURRENT,
    SNIFFED_STATUS,
    SNIFFED_FIELD_COUNT,
};

inline constexpr const char *SNIFFED_FIELD_NAMES[SNIFFED_FIELD_COUNT] {
    "torque_enabled", "position", "speed", "load",
    "voltage", "temperature", "moving", "current", "status",
};

struct ServoState {
    uint8_t id;
    uint8_t model_l;
    uint8_t model_h;
    bool model_valid;
    uint8_t mode;
    bool mode_valid;
    int32_t position;
    int32_t speed;
    int32_t load;
    int32_t current;
    uint8_t voltage;
    uint8_t temperature;
    bool torque_enabled;
    bool moving;
    uint8_t status_flags;  // Servo status register (SMS_STS_STATUS_* error bits)
    bool telemetry_valid;
    uint64_t telemetry_updated_at_ms;
    std::array<uint8_t, RAM_REGISTER_COUNT> ram_registers;
    /* Passthrough/snoop: values come only from replies to another controller's queries. */
    bool sniffed;
    uint16_t sniffed_fields;  // Bitmask of SniffedField values seen
    uint32_t sniffed_seen_at_ms;  // Last valid reply, 0 if none yet
    std::array<uint32_t, SNIFFED_FIELD_COUNT> sniffed_field_at_ms;
};

struct EepromRegisterValue {
    uint8_t address;
    uint8_t value;
};

struct ServoConfigurationUpdate {
    bool set_id;
    uint8_t id;
    bool set_baud_rate;
    uint8_t baud_rate_code;
    bool set_min_angle_limit;
    uint16_t min_angle_limit;
    bool set_max_angle_limit;
    uint16_t max_angle_limit;
    bool set_p_coefficient;
    uint8_t p_coefficient;
    bool set_i_coefficient;
    uint8_t i_coefficient;
    bool set_d_coefficient;
    uint8_t d_coefficient;
    bool set_max_torque;
    uint16_t max_torque;
    bool set_position_offset;
    uint16_t position_offset;
    bool set_mode;
    uint8_t mode;
};

struct BusMetrics {
    float utilization_percent;
    float rx_bytes_per_second;
    float tx_bytes_per_second;
};

struct TelemetryIntervals {
    uint32_t idle_ms;
    uint32_t moving_ms;
    uint32_t idle_default_ms;
    uint32_t moving_default_ms;
    bool saved_in_nvs;
};

using TelemetryUpdateCallback = void (*)(void);

using ServoStateArray = std::array<ServoState, MAX_DETECTED_SERVOS>;
using EepromRegisterArray = std::array<EepromRegisterValue, EEPROM_REGISTER_COUNT>;

struct ServoConfigurationResult {
    uint8_t servo_id;
    uint8_t baud_rate_code;
    size_t changed_field_count;
    bool identity_changed;
    EepromRegisterArray registers;
};

/* Initialize the servo UART and attach the protocol driver. With start_claimed
 * the bus starts claimed (see claim_bus()), so nothing is ever transmitted. */
esp_err_t init(bool start_claimed = false);
esp_err_t scan(uint8_t first_id = MIN_ID, uint8_t last_id = MAX_ID);
esp_err_t get_states(ServoStateArray &states, size_t *count);
esp_err_t set_torque_enabled(uint8_t servo_id, bool enabled);
/* Broadcast torque disable to every servo on the bus, detected or not. */
esp_err_t disable_all_torque(void);
esp_err_t write_position(uint8_t servo_id, uint16_t position, uint16_t speed,
                         uint8_t acceleration);
esp_err_t write_motor_speed(uint8_t servo_id, int16_t speed);
esp_err_t write_step(uint8_t servo_id, int16_t step_count, uint16_t speed,
                     uint8_t acceleration);
esp_err_t read_eeprom_registers(uint8_t servo_id, EepromRegisterArray *registers);
esp_err_t update_configuration(uint8_t servo_id,
                               const ServoConfigurationUpdate &update,
                               ServoConfigurationResult *result);
esp_err_t get_bus_metrics(BusMetrics *metrics);

/* Setup helper: identify and renumber a single servo connected on its own. */
struct SetupServoInfo {
    uint8_t id;
    uint8_t baud_rate_code;
    uint8_t model_l;
    uint8_t model_h;
    bool model_valid;
};
/* Broadcast-ping at the bus baud rate, or at every servo baud rate when
 * all_baud_rates is set. Returns ESP_ERR_NOT_FOUND when nothing answers and
 * ESP_ERR_INVALID_STATE when more than one servo answers. */
esp_err_t setup_find_servo(bool all_baud_rates, SetupServoInfo *info);
/* Write a new ID and baud rate to the servo found by setup_find_servo() and
 * verify them by reading back at the new rate. The controller keeps its own
 * bus baud rate. Refused (ESP_ERR_INVALID_STATE) when more than one servo is
 * connected. */
esp_err_t setup_apply(uint8_t id, uint8_t baud_rate_code, uint8_t new_id,
                      uint8_t new_baud_rate_code, SetupServoInfo *result);
esp_err_t request_rescan(void);
esp_err_t get_baud_rate(uint32_t *baud_rate, bool *saved_in_nvs, uint32_t *default_baud_rate);
esp_err_t set_baud_rate(uint32_t baud_rate);
esp_err_t reset_baud_rate(void);
esp_err_t get_telemetry_intervals(TelemetryIntervals *intervals);
esp_err_t set_telemetry_intervals(uint32_t idle_ms, uint32_t moving_ms);
esp_err_t reset_telemetry_intervals(void);
esp_err_t set_telemetry_update_callback(TelemetryUpdateCallback callback);

/* Claim the servo bus for passthrough or snoop. Telemetry polling stops and all
 * bus operations return ESP_ERR_NOT_ALLOWED until release_bus() is called.
 * Succeeds if the bus was claimed at init and no forwarding/snoop is running. */
esp_err_t claim_bus(uint32_t *baud_rate);
/* Forward raw bytes between the servo bus and host_port. Requires a claimed bus
 * and an installed driver on host_port. Forwarded bytes feed the bus metrics. */
esp_err_t start_passthrough_forwarding(uart_port_t host_port);
/* Listen to the servo bus without ever transmitting. Requires a claimed bus.
 * Observed traffic feeds the bus metrics and sniffed servo states. */
esp_err_t start_snooping(void);
/* Stop forwarding or snooping but keep the bus claimed, so another
 * passthrough/snoop session can start without any bus traffic in between. */
esp_err_t stop_bus_tasks(void);
/* Stop forwarding or snooping, release the bus and request a rescan. */
esp_err_t release_bus(void);
bool is_bus_claimed(void);

}
