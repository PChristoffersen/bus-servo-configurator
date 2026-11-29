#include "web_server.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include <cJSON.h>
#include <esp_http_server.h>
#include <esp_app_desc.h>
#include <esp_image_format.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "idle_manager.h"
#include "bus_mode.h"
#include "servo.h"
#include "telemetry_history.h"
#include "packet_log.h"
#include "wifi.h"

namespace web_server {

static constexpr char TAG[] = "web_server";
static constexpr size_t MAX_WS_MESSAGE_SIZE = 16;
static constexpr size_t MAX_SETTINGS_BODY_SIZE = 1024;
static constexpr size_t MAX_OPEN_SOCKETS = 4;
static httpd_handle_t server = nullptr;
static bool restart_scheduled = false;
static bool ota_in_progress = false;
static constexpr size_t OTA_CHUNK_SIZE = 4096;
// Give up when no data arrives for this many receive timeouts (5 s each by default).
static constexpr int OTA_MAX_IDLE_TIMEOUTS = 6;
static portMUX_TYPE status_push_mux = portMUX_INITIALIZER_UNLOCKED;
static bool status_push_work_pending = false;

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t favicon_ico_start[] asm("_binary_favicon_ico_start");
extern const uint8_t favicon_ico_end[] asm("_binary_favicon_ico_end");

 /* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static const char *bus_unavailable_message(void)
{
    return bus_mode::get_mode() == bus_mode::Mode::Snoop
        ? "The servo bus is in snoop mode"
        : "Servo passthrough is active";
}

static esp_err_t index_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request,
                           reinterpret_cast<const char *>(index_html_start),
                           index_html_end - index_html_start);
}

static esp_err_t favicon_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "image/x-icon");
    httpd_resp_set_hdr(request, "Cache-Control", "public, max-age=86400");
    return httpd_resp_send(request,
                           reinterpret_cast<const char *>(favicon_ico_start),
                           favicon_ico_end - favicon_ico_start);
}

static esp_err_t send_text_frame(httpd_req_t *request, const char *text)
{
    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_TEXT;
    frame.final = true;
    frame.payload = reinterpret_cast<uint8_t *>(const_cast<char *>(text));
    frame.len = strlen(text);
    return httpd_ws_send_frame(request, &frame);
}

static bool add_sniffed_state(cJSON *item, const servo::ServoState &state)
{
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    if (!cJSON_AddBoolToObject(item, "sniffed", true) ||
        (state.sniffed_seen_at_ms != 0 &&
         !cJSON_AddNumberToObject(item, "last_seen_age_ms",
                                  now_ms - state.sniffed_seen_at_ms))) {
        return false;
    }
    cJSON *ages = cJSON_AddObjectToObject(item, "field_age_ms");
    if (!ages) {
        return false;
    }
    for (size_t field = 0; field < servo::SNIFFED_FIELD_COUNT; field++) {
        if ((state.sniffed_fields & (1U << field)) &&
            !cJSON_AddNumberToObject(ages, servo::SNIFFED_FIELD_NAMES[field],
                                     now_ms - state.sniffed_field_at_ms[field])) {
            return false;
        }
    }
    return true;
}

static bool add_servo_state(cJSON *array, const servo::ServoState &state)
{
    cJSON *item = cJSON_CreateObject();
    if (!item) {
        return false;
    }

    char ram_registers_hex[servo::RAM_REGISTER_COUNT * 2 + 1] = {};
    for (size_t i = 0; i < servo::RAM_REGISTER_COUNT; i++) {
        snprintf(&ram_registers_hex[i * 2], sizeof(ram_registers_hex) - i * 2,
                 "%02X", static_cast<unsigned>(state.ram_registers[i]));
    }

    if (!cJSON_AddNumberToObject(item, "id", state.id) ||
        !cJSON_AddNumberToObject(item, "model_l", state.model_l) ||
        !cJSON_AddNumberToObject(item, "model_h", state.model_h) ||
        !cJSON_AddBoolToObject(item, "model_valid", state.model_valid) ||
        !cJSON_AddNumberToObject(item, "mode", state.mode) ||
        !cJSON_AddBoolToObject(item, "mode_valid", state.mode_valid) ||
        !cJSON_AddNumberToObject(item, "position", state.position) ||
        !cJSON_AddNumberToObject(item, "speed", state.speed) ||
        !cJSON_AddNumberToObject(item, "load", state.load) ||
        !cJSON_AddNumberToObject(item, "current", state.current) ||
        !cJSON_AddNumberToObject(item, "voltage", state.voltage) ||
        !cJSON_AddNumberToObject(item, "temperature", state.temperature) ||
        !cJSON_AddBoolToObject(item, "torque_enabled", state.torque_enabled) ||
        !cJSON_AddBoolToObject(item, "moving", state.moving) ||
        !cJSON_AddNumberToObject(item, "status_flags", state.status_flags) ||
        !cJSON_AddBoolToObject(item, "telemetry_valid", state.telemetry_valid) ||
        !cJSON_AddNumberToObject(item, "telemetry_updated_at_ms",
                                 static_cast<double>(state.telemetry_updated_at_ms)) ||
        !cJSON_AddStringToObject(item, "ram_registers_hex", ram_registers_hex)) {
        cJSON_Delete(item);
        return false;
    }
    if (state.sniffed && !add_sniffed_state(item, state)) {
        cJSON_Delete(item);
        return false;
    }

    if (!cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

static esp_err_t build_status_payload(char **payload_out, size_t *payload_len_out)
{
    if (!payload_out || !payload_len_out) {
        return ESP_ERR_INVALID_ARG;
    }

    *payload_out = nullptr;
    *payload_len_out = 0;
    servo::ServoStateArray servos{};
    size_t servo_count = 0;
    esp_err_t err = servo::get_states(servos, &servo_count);
    if (err != ESP_OK) {
        return err;
    }
    servo::BusMetrics bus_metrics{};
    err = servo::get_bus_metrics(&bus_metrics);
    if (err != ESP_OK) {
        return err;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    if (!cJSON_AddStringToObject(root, "type", "status") ||
        !cJSON_AddNumberToObject(root, "uptime_ms",
                                 static_cast<double>(esp_timer_get_time() / 1000)) ||
    !cJSON_AddNumberToObject(root, "bus_utilization_percent", bus_metrics.utilization_percent) ||
    !cJSON_AddNumberToObject(root, "bus_rx_bytes_per_second", bus_metrics.rx_bytes_per_second) ||
    !cJSON_AddNumberToObject(root, "bus_tx_bytes_per_second", bus_metrics.tx_bytes_per_second) ||
    !cJSON_AddStringToObject(root, "bus_mode", bus_mode::mode_name(bus_mode::get_mode()))) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }

    cJSON *servo_list = cJSON_CreateArray();
    if (!servo_list) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < servo_count; i++) {
        if (!add_servo_state(servo_list, servos[i])) {
            cJSON_Delete(servo_list);
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
    }
    if (!cJSON_AddItemToObject(root, "servos", servo_list)) {
        cJSON_Delete(servo_list);
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }

    char *payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!payload) {
        return ESP_ERR_NO_MEM;
    }
    *payload_out = payload;
    *payload_len_out = strlen(payload);
    return ESP_OK;
}

static esp_err_t send_status_frame(httpd_req_t *request)
{
    char *payload = nullptr;
    size_t payload_len = 0;
    esp_err_t err = build_status_payload(&payload, &payload_len);
    if (err != ESP_OK) {
        return err;
    }

    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_TEXT;
    frame.final = true;
    frame.payload = reinterpret_cast<uint8_t *>(payload);
    frame.len = payload_len;
    err = httpd_ws_send_frame(request, &frame);
    cJSON_free(payload);
    return err;
}

static esp_err_t send_eeprom_registers_frame(httpd_req_t *request, uint8_t servo_id)
{
    servo::EepromRegisterArray registers{};
    const esp_err_t read_err = servo::read_eeprom_registers(servo_id, &registers);
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return ESP_ERR_NO_MEM;
    }

    const bool read_succeeded = read_err == ESP_OK;
    const char *type = read_succeeded ? "eeprom_registers" : "eeprom_registers_error";
    if (!cJSON_AddStringToObject(root, "type", type) ||
        !cJSON_AddNumberToObject(root, "servo_id", servo_id)) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }

    if (read_succeeded) {
        cJSON *register_list = cJSON_CreateArray();
        if (!register_list) {
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
        for (const servo::EepromRegisterValue &reg : registers) {
            cJSON *register_item = cJSON_CreateObject();
            if (!register_item ||
                !cJSON_AddNumberToObject(register_item, "address", reg.address) ||
                !cJSON_AddNumberToObject(register_item, "value", reg.value) ||
                !cJSON_AddItemToArray(register_list, register_item)) {
                cJSON_Delete(register_item);
                cJSON_Delete(register_list);
                cJSON_Delete(root);
                return ESP_ERR_NO_MEM;
            }
        }
        if (!cJSON_AddItemToObject(root, "registers", register_list)) {
            cJSON_Delete(register_list);
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
    } else {
        const char *message = read_err == ESP_ERR_NOT_FOUND
            ? "Servo is no longer detected"
            : read_err == ESP_ERR_NOT_ALLOWED ? bus_unavailable_message()
            : "Unable to read EEPROM registers";
        if (!cJSON_AddStringToObject(root, "message", message)) {
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
    }

    char *payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!payload) {
        return ESP_ERR_NO_MEM;
    }

    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_TEXT;
    frame.final = true;
    frame.payload = reinterpret_cast<uint8_t *>(payload);
    frame.len = strlen(payload);
    const esp_err_t err = httpd_ws_send_frame(request, &frame);
    cJSON_free(payload);
    return err;
}

static void send_status_update_work(void *)
{
    portENTER_CRITICAL(&status_push_mux);
    status_push_work_pending = false;
    portEXIT_CRITICAL(&status_push_mux);

    int client_fds[MAX_OPEN_SOCKETS] = {};
    size_t client_count = MAX_OPEN_SOCKETS;
    esp_err_t err = httpd_get_client_list(server, &client_count, client_fds);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Unable to list WebSocket clients: %s", esp_err_to_name(err));
        return;
    }

    bool has_websocket_client = false;
    for (size_t i = 0; i < client_count; i++) {
        if (httpd_ws_get_fd_info(server, client_fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            has_websocket_client = true;
            break;
        }
    }
    if (!has_websocket_client) {
        return;
    }

    char *payload = nullptr;
    size_t payload_len = 0;
    err = build_status_payload(&payload, &payload_len);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Unable to build WebSocket status update: %s", esp_err_to_name(err));
        return;
    }

    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_TEXT;
    frame.final = true;
    frame.payload = reinterpret_cast<uint8_t *>(payload);
    frame.len = payload_len;
    for (size_t i = 0; i < client_count; i++) {
        if (httpd_ws_get_fd_info(server, client_fds[i]) != HTTPD_WS_CLIENT_WEBSOCKET) {
            continue;
        }
        err = httpd_ws_send_frame_async(server, client_fds[i], &frame);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "WebSocket status send to fd %d failed: %s",
                     client_fds[i], esp_err_to_name(err));
        }
    }
    cJSON_free(payload);
}

static void queue_status_update(void)
{
    if (!server) {
        return;
    }

    portENTER_CRITICAL(&status_push_mux);
    const bool should_queue = !status_push_work_pending;
    status_push_work_pending = true;
    portEXIT_CRITICAL(&status_push_mux);
    if (!should_queue) {
        return;
    }

    const esp_err_t err = httpd_queue_work(server, send_status_update_work, nullptr);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&status_push_mux);
        status_push_work_pending = false;
        portEXIT_CRITICAL(&status_push_mux);
        ESP_LOGW(TAG, "Unable to queue WebSocket status update: %s", esp_err_to_name(err));
    }
}

static esp_err_t send_json_response(httpd_req_t *request, cJSON *root)
{
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    char *payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!payload) {
        return ESP_ERR_NO_MEM;
    }

    httpd_resp_set_type(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    const esp_err_t err = httpd_resp_send(request, payload, HTTPD_RESP_USE_STRLEN);
    cJSON_free(payload);
    return err;
}

static esp_err_t send_api_error(httpd_req_t *request, const char *status, const char *message)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(root, "error", message);
    httpd_resp_set_status(request, status);
    return send_json_response(request, root);
}

static esp_err_t read_json_body(httpd_req_t *request, cJSON **root)
{
    if (!root || request->content_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (request->content_len > MAX_SETTINGS_BODY_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    const size_t body_size = request->content_len;
    char *body = static_cast<char *>(calloc(body_size + 1, 1));
    if (!body) {
        return ESP_ERR_NO_MEM;
    }

    size_t received = 0;
    while (received < body_size) {
        const int result = httpd_req_recv(request, body + received, body_size - received);
        if (result <= 0) {
            free(body);
            return ESP_FAIL;
        }
        received += result;
    }

    *root = cJSON_ParseWithLength(body, body_size);
    free(body);
    return *root ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static bool copy_json_string(const cJSON *root, const char *key, char *value, size_t size)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || !item->valuestring || strlen(item->valuestring) >= size) {
        return false;
    }
    snprintf(value, size, "%s", item->valuestring);
    return true;
}

static bool get_optional_uint(const cJSON *root,
                             const char *key,
                             uint32_t maximum,
                             bool *present,
                             uint32_t *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    *present = item != nullptr;
    *value = 0;
    if (!item) {
        return true;
    }
    if (!cJSON_IsNumber(item) || item->valuedouble < 0 ||
        item->valuedouble > maximum ||
        item->valuedouble != static_cast<double>(static_cast<uint32_t>(item->valuedouble))) {
        return false;
    }
    *value = static_cast<uint32_t>(item->valuedouble);
    return true;
}

static bool get_optional_int(const cJSON *root,
                             const char *key,
                             int32_t minimum,
                             int32_t maximum,
                             bool *present,
                             int32_t *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    *present = item != nullptr;
    *value = 0;
    if (!item) {
        return true;
    }
    if (!cJSON_IsNumber(item) || item->valuedouble < minimum ||
        item->valuedouble > maximum ||
        item->valuedouble != static_cast<double>(static_cast<int32_t>(item->valuedouble))) {
        return false;
    }
    *value = static_cast<int32_t>(item->valuedouble);
    return true;
}

static bool get_optional_password(const cJSON *root, const char *key, const char **password)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!item || cJSON_IsNull(item)) {
        *password = nullptr;
        return true;
    }
    if (!cJSON_IsString(item) || !item->valuestring) {
        return false;
    }
    *password = item->valuestring;
    return true;
}

static esp_err_t settings_get_handler(httpd_req_t *request)
{
    wifi::Settings wifi_settings = {};
    uint32_t idle_timeout_seconds = 0;
    uint32_t idle_timeout_default_seconds = 0;
    bool idle_timeout_saved = false;
    uint32_t servo_baud_rate = 0;
    uint32_t servo_baud_rate_default = 0;
    bool servo_baud_rate_saved = false;
    servo::TelemetryIntervals telemetry_intervals{};
    esp_err_t err = wifi::get_settings(&wifi_settings);
    if (err == ESP_OK) {
        err = idle_manager::get_timeout(&idle_timeout_seconds, &idle_timeout_saved,
                                        &idle_timeout_default_seconds);
    }
    if (err == ESP_OK) {
        err = servo::get_baud_rate(&servo_baud_rate, &servo_baud_rate_saved,
                                   &servo_baud_rate_default);
    }
    if (err == ESP_OK) {
        err = servo::get_telemetry_intervals(&telemetry_intervals);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot read settings: %s", esp_err_to_name(err));
        return send_api_error(request, "500 Internal Server Error", "Unable to read settings");
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(root, "wifi_mode", wifi_settings.mode);
    cJSON_AddStringToObject(root, "sta_ssid", wifi_settings.sta_ssid);
    cJSON_AddStringToObject(root, "ap_ssid", wifi_settings.ap_ssid);
    cJSON_AddStringToObject(root, "ap_subnet", wifi_settings.ap_subnet);
    cJSON_AddStringToObject(root, "mdns_hostname", wifi_settings.mdns_hostname);
    cJSON_AddBoolToObject(root, "sta_password_configured", wifi_settings.sta_password_configured);
    cJSON_AddBoolToObject(root, "ap_password_configured", wifi_settings.ap_password_configured);
    cJSON_AddNumberToObject(root, "idle_timeout_seconds", idle_timeout_seconds);
    cJSON_AddNumberToObject(root, "idle_timeout_default_seconds", idle_timeout_default_seconds);
    cJSON_AddBoolToObject(root, "idle_timeout_saved", idle_timeout_saved);
    cJSON_AddNumberToObject(root, "servo_baud_rate", servo_baud_rate);
    cJSON_AddNumberToObject(root, "servo_baud_rate_default", servo_baud_rate_default);
    cJSON_AddNumberToObject(root, "passthrough_console_baud_rate",
                            bus_mode::console_baud_rate(servo_baud_rate));
    cJSON_AddBoolToObject(root, "servo_baud_rate_saved", servo_baud_rate_saved);
    cJSON_AddNumberToObject(root, "servo_telemetry_idle_interval_ms",
                             telemetry_intervals.idle_ms);
    cJSON_AddNumberToObject(root, "servo_telemetry_idle_interval_default_ms",
                             telemetry_intervals.idle_default_ms);
    cJSON_AddNumberToObject(root, "servo_telemetry_moving_interval_ms",
                             telemetry_intervals.moving_ms);
    cJSON_AddNumberToObject(root, "servo_telemetry_moving_interval_default_ms",
                             telemetry_intervals.moving_default_ms);
    cJSON_AddBoolToObject(root, "servo_telemetry_intervals_saved",
                          telemetry_intervals.saved_in_nvs);

    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *running = esp_ota_get_running_partition();
    // The compile date in the app description is only refreshed on a clean build,
    // so the ELF hash identifies the build instead.
    char build_id[9] = {};
    esp_app_get_elf_sha256(build_id, sizeof(build_id));
    cJSON_AddStringToObject(root, "firmware_version", app->version);
    cJSON_AddStringToObject(root, "firmware_build_id", build_id);
    cJSON_AddStringToObject(root, "firmware_idf_version", app->idf_ver);
    cJSON_AddStringToObject(root, "firmware_partition", running ? running->label : "");
    const esp_partition_t *update_slot = esp_ota_get_next_update_partition(nullptr);
    cJSON_AddNumberToObject(root, "firmware_max_size", update_slot ? update_slot->size : 0);

    cJSON *baud_rates = cJSON_CreateArray();
    if (!baud_rates) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    for (uint32_t baud_rate : servo::BAUD_RATES) {
        cJSON *item = cJSON_CreateNumber(baud_rate);
        if (!item || !cJSON_AddItemToArray(baud_rates, item)) {
            cJSON_Delete(item);
            cJSON_Delete(baud_rates);
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }
    }
    if (!cJSON_AddItemToObject(root, "servo_baud_rates", baud_rates)) {
        cJSON_Delete(baud_rates);
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    return send_json_response(request, root);
}

static esp_err_t settings_network_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Settings request is too large" : "Invalid settings request");
    }

    wifi::Settings settings = {};
    const bool fields_valid = copy_json_string(root, "wifi_mode", settings.mode, sizeof(settings.mode)) &&
        copy_json_string(root, "sta_ssid", settings.sta_ssid, sizeof(settings.sta_ssid)) &&
        copy_json_string(root, "ap_ssid", settings.ap_ssid, sizeof(settings.ap_ssid)) &&
        copy_json_string(root, "ap_subnet", settings.ap_subnet, sizeof(settings.ap_subnet)) &&
        copy_json_string(root, "mdns_hostname", settings.mdns_hostname, sizeof(settings.mdns_hostname));
    const char *sta_password = nullptr;
    const char *ap_password = nullptr;
    const bool passwords_valid = get_optional_password(root, "sta_password", &sta_password) &&
                                 get_optional_password(root, "ap_password", &ap_password);
    if (!fields_valid || !passwords_valid) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Invalid or oversized settings field");
    }

    err = wifi::save_settings(&settings, sta_password, ap_password);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_SIZE;
        ESP_LOGW(TAG, "Network settings save failed: %s", esp_err_to_name(err));
        return send_api_error(request, invalid ? "400 Bad Request" : "500 Internal Server Error",
                              invalid ? "Check the network settings and password requirements" :
                                        "Unable to save network settings");
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "restart_required", true);
    return send_json_response(request, response);
}

static esp_err_t settings_display_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Settings request is too large" : "Invalid settings request");
    }

    const cJSON *use_default = cJSON_GetObjectItemCaseSensitive(root, "use_default");
    if (cJSON_IsTrue(use_default)) {
        err = idle_manager::reset_timeout();
    } else {
        const cJSON *timeout = cJSON_GetObjectItemCaseSensitive(root, "idle_timeout_seconds");
        if (!cJSON_IsNumber(timeout) || timeout->valuedouble < 0 || timeout->valuedouble > 86400 ||
            timeout->valuedouble != static_cast<uint32_t>(timeout->valuedouble)) {
            cJSON_Delete(root);
            return send_api_error(request, "400 Bad Request", "Idle timeout must be a whole number from 0 to 86400");
        }
        err = idle_manager::set_timeout(static_cast<uint32_t>(timeout->valuedouble));
    }
    cJSON_Delete(root);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Display settings save failed: %s", esp_err_to_name(err));
        return send_api_error(request, "500 Internal Server Error", "Unable to save display settings");
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "restart_required", false);
    return send_json_response(request, response);
}

static esp_err_t settings_servo_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Settings request is too large" : "Invalid settings request");
    }

    const cJSON *use_default = cJSON_GetObjectItemCaseSensitive(root, "use_default");
    const cJSON *use_telemetry_defaults =
        cJSON_GetObjectItemCaseSensitive(root, "use_telemetry_defaults");
    const cJSON *idle_interval =
        cJSON_GetObjectItemCaseSensitive(root, "servo_telemetry_idle_interval_ms");
    const cJSON *moving_interval =
        cJSON_GetObjectItemCaseSensitive(root, "servo_telemetry_moving_interval_ms");
    const bool telemetry_request = cJSON_IsTrue(use_telemetry_defaults) ||
                                   idle_interval || moving_interval;
    if (cJSON_IsTrue(use_telemetry_defaults)) {
        err = servo::reset_telemetry_intervals();
    } else if (idle_interval || moving_interval) {
        if (!cJSON_IsNumber(idle_interval) || !cJSON_IsNumber(moving_interval) ||
            idle_interval->valuedouble < servo::MIN_TELEMETRY_POLL_INTERVAL_MS ||
            idle_interval->valuedouble > servo::MAX_TELEMETRY_POLL_INTERVAL_MS ||
            moving_interval->valuedouble < servo::MIN_TELEMETRY_POLL_INTERVAL_MS ||
            moving_interval->valuedouble > servo::MAX_TELEMETRY_POLL_INTERVAL_MS ||
            idle_interval->valuedouble != static_cast<uint32_t>(idle_interval->valuedouble) ||
            moving_interval->valuedouble != static_cast<uint32_t>(moving_interval->valuedouble)) {
            cJSON_Delete(root);
            return send_api_error(request, "400 Bad Request",
                                  "Telemetry intervals must be whole milliseconds from 20 to 60000");
        }
        err = servo::set_telemetry_intervals(
            static_cast<uint32_t>(idle_interval->valuedouble),
            static_cast<uint32_t>(moving_interval->valuedouble));
    } else if (cJSON_IsTrue(use_default)) {
        err = servo::reset_baud_rate();
    } else {
        const cJSON *baud_rate = cJSON_GetObjectItemCaseSensitive(root, "servo_baud_rate");
        if (!cJSON_IsNumber(baud_rate) || baud_rate->valuedouble < 0 ||
            baud_rate->valuedouble > 1000000 ||
            baud_rate->valuedouble != static_cast<uint32_t>(baud_rate->valuedouble)) {
            cJSON_Delete(root);
            return send_api_error(request, "400 Bad Request", "Servo baud rate must be a whole number");
        }
        err = servo::set_baud_rate(static_cast<uint32_t>(baud_rate->valuedouble));
    }
    cJSON_Delete(root);
    if (err == ESP_ERR_NOT_ALLOWED) {
        return send_api_error(request, "409 Conflict", bus_unavailable_message());
    }
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "Servo setting save failed: %s", esp_err_to_name(err));
        const char *invalid_message = telemetry_request
            ? "Moving telemetry interval must not exceed the idle interval"
            : "Unsupported servo baud rate";
        const char *save_message = telemetry_request
            ? "Unable to save telemetry intervals"
            : "Unable to save servo baud rate";
        return send_api_error(request, invalid ? "400 Bad Request" : "500 Internal Server Error",
                              invalid ? invalid_message : save_message);
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "restart_required", false);
    return send_json_response(request, response);
}

static bool add_eeprom_register_array(cJSON *root,
                                      const servo::EepromRegisterArray &registers)
{
    cJSON *register_list = cJSON_CreateArray();
    if (!register_list) {
        return false;
    }
    for (const servo::EepromRegisterValue &reg : registers) {
        cJSON *item = cJSON_CreateObject();
        if (!item ||
            !cJSON_AddNumberToObject(item, "address", reg.address) ||
            !cJSON_AddNumberToObject(item, "value", reg.value) ||
            !cJSON_AddItemToArray(register_list, item)) {
            cJSON_Delete(item);
            cJSON_Delete(register_list);
            return false;
        }
    }
    if (!cJSON_AddItemToObject(root, "registers", register_list)) {
        cJSON_Delete(register_list);
        return false;
    }
    return true;
}

static esp_err_t send_servo_configuration_response(
    httpd_req_t *request,
    const servo::ServoConfigurationResult &result,
    bool succeeded,
    const char *message = nullptr,
    const char *status = nullptr)
{
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    if (!cJSON_AddBoolToObject(response, "ok", succeeded) ||
        !cJSON_AddNumberToObject(response, "servo_id", result.servo_id) ||
        !cJSON_AddNumberToObject(response, "baud_rate_code", result.baud_rate_code) ||
        !cJSON_AddNumberToObject(response, "changed_field_count",
                                 static_cast<double>(result.changed_field_count)) ||
        !cJSON_AddBoolToObject(response, "identity_changed", result.identity_changed) ||
        (message && !cJSON_AddStringToObject(response, "error", message)) ||
        ((succeeded || result.changed_field_count > 0) &&
         !add_eeprom_register_array(response, result.registers))) {
        cJSON_Delete(response);
        return ESP_ERR_NO_MEM;
    }
    if (status) {
        httpd_resp_set_status(request, status);
    }
    return send_json_response(request, response);
}

static esp_err_t servo_configuration_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Configuration request is too large"
                                        : "Invalid configuration request");
    }

    uint32_t value = 0;
    bool present = false;
    if (!get_optional_uint(root, "servo_id", servo::MAX_ID, &present, &value) || !present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "A valid servo ID is required");
    }
    const uint8_t servo_id = static_cast<uint8_t>(value);
    servo::ServoConfigurationUpdate update{};
    const auto read_field = [root](const char *key, uint32_t maximum,
                                   bool *set, uint32_t *field_value) {
        return get_optional_uint(root, key, maximum, set, field_value);
    };

    if (!read_field("id", servo::MAX_ID, &update.set_id, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Servo ID must be between 0 and 253");
    }
    update.id = static_cast<uint8_t>(value);
    if (!read_field("baud_rate_code", servo::SERVO_EEPROM_BAUD_RATE_COUNT - 1,
                    &update.set_baud_rate, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Unsupported servo baud rate code");
    }
    update.baud_rate_code = static_cast<uint8_t>(value);
    if (!read_field("min_angle_limit", 4095, &update.set_min_angle_limit, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Minimum angle limit must be 0 to 4095");
    }
    update.min_angle_limit = static_cast<uint16_t>(value);
    if (!read_field("max_angle_limit", 4095, &update.set_max_angle_limit, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Maximum angle limit must be 0 to 4095");
    }
    update.max_angle_limit = static_cast<uint16_t>(value);
    if (!read_field("p_coefficient", UINT8_MAX, &update.set_p_coefficient, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "P coefficient must be 0 to 255");
    }
    update.p_coefficient = static_cast<uint8_t>(value);
    if (!read_field("i_coefficient", UINT8_MAX, &update.set_i_coefficient, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "I coefficient must be 0 to 255");
    }
    update.i_coefficient = static_cast<uint8_t>(value);
    if (!read_field("d_coefficient", UINT8_MAX, &update.set_d_coefficient, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "D coefficient must be 0 to 255");
    }
    update.d_coefficient = static_cast<uint8_t>(value);
    if (!read_field("max_torque", 1000, &update.set_max_torque, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Maximum torque must be 0 to 1000");
    }
    update.max_torque = static_cast<uint16_t>(value);
    if (!read_field("position_offset", servo::MAX_POSITION_OFFSET,
                    &update.set_position_offset, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Position offset must be 0 to 4095");
    }
    update.position_offset = static_cast<uint16_t>(value);
    if (!read_field("mode", servo::MAX_SERVO_MODE, &update.set_mode, &value)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Servo mode must be 0 to 3");
    }
    update.mode = static_cast<uint8_t>(value);
    cJSON_Delete(root);

    servo::ServoConfigurationResult result{};
    err = servo::update_configuration(servo_id, update, &result);
    if (err == ESP_OK) {
        return send_servo_configuration_response(request, result, true);
    }

    if (err == ESP_ERR_NOT_ALLOWED) {
        return send_servo_configuration_response(
            request, result, false, bus_unavailable_message(), "409 Conflict");
    }
    ESP_LOGE(TAG, "Servo configuration update failed: %s", esp_err_to_name(err));
    if (err == ESP_ERR_INVALID_ARG) {
        return send_servo_configuration_response(
            request, result, false, "Invalid values or minimum angle exceeds maximum angle",
            "400 Bad Request");
    }
    if (err == ESP_ERR_NOT_FOUND) {
        return send_servo_configuration_response(
            request, result, false, "Servo is no longer detected", "404 Not Found");
    }
    if (err == ESP_ERR_INVALID_STATE) {
        const char *message = update.set_id || update.set_baud_rate
            ? "ID and baud changes require exactly one stationary detected servo"
            : "Servo must be stationary before EEPROM settings can be changed";
        return send_servo_configuration_response(
            request, result, false, message, "409 Conflict");
    }
    return send_servo_configuration_response(
        request, result, false, "Unable to update servo EEPROM configuration",
        "500 Internal Server Error");
}

static esp_err_t send_servo_command_error(httpd_req_t *request, esp_err_t err,
                                          const char *invalid_state_status,
                                          const char *invalid_state_message)
{
    if (err == ESP_ERR_NOT_FOUND) {
        return send_api_error(request, "404 Not Found", "Servo is no longer detected");
    }
    if (err == ESP_ERR_INVALID_ARG) {
        return send_api_error(request, "400 Bad Request", "Invalid servo command values");
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return send_api_error(request, invalid_state_status, invalid_state_message);
    }
    if (err == ESP_ERR_NOT_ALLOWED) {
        return send_api_error(request, "409 Conflict", bus_unavailable_message());
    }

    ESP_LOGE(TAG, "Servo command failed: %s", esp_err_to_name(err));
    return send_api_error(request, "500 Internal Server Error",
                          "Unable to execute servo command");
}

static esp_err_t send_servo_command_success(httpd_req_t *request)
{
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    if (!cJSON_AddBoolToObject(response, "ok", true)) {
        cJSON_Delete(response);
        return ESP_ERR_NO_MEM;
    }
    return send_json_response(request, response);
}

static esp_err_t servo_torque_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Servo command is too large"
                                        : "Invalid servo torque request");
    }

    uint32_t servo_id_value = 0;
    bool servo_id_present = false;
    if (!get_optional_uint(root, "servo_id", servo::MAX_ID, &servo_id_present,
                           &servo_id_value) ||
        !servo_id_present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "A valid servo ID is required");
    }
    const cJSON *enabled_item = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    if (!cJSON_IsBool(enabled_item)) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Enabled must be a boolean");
    }
    const bool enabled = cJSON_IsTrue(enabled_item);
    cJSON_Delete(root);

    err = servo::set_torque_enabled(static_cast<uint8_t>(servo_id_value), enabled);
    if (err != ESP_OK) {
        return send_servo_command_error(request, err, "503 Service Unavailable",
                                        "Servo bus is not ready");
    }
    return send_servo_command_success(request);
}

static esp_err_t send_setup_servo(httpd_req_t *request, const servo::SetupServoInfo &info)
{
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    if (!cJSON_AddBoolToObject(response, "ok", true) ||
        !cJSON_AddNumberToObject(response, "id", info.id) ||
        !cJSON_AddNumberToObject(response, "baud_rate_code", info.baud_rate_code) ||
        !cJSON_AddNumberToObject(response, "baud_rate", servo::BAUD_RATES[info.baud_rate_code]) ||
        !cJSON_AddBoolToObject(response, "model_valid", info.model_valid) ||
        !cJSON_AddNumberToObject(response, "model_l", info.model_l) ||
        !cJSON_AddNumberToObject(response, "model_h", info.model_h)) {
        cJSON_Delete(response);
        return ESP_ERR_NO_MEM;
    }
    return send_json_response(request, response);
}

static esp_err_t setup_find_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    if (read_json_body(request, &root) != ESP_OK) {
        return send_api_error(request, "400 Bad Request", "Invalid setup request");
    }
    const bool all_baud_rates = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "all_baud_rates"));
    cJSON_Delete(root);

    servo::SetupServoInfo info{};
    const esp_err_t err = servo::setup_find_servo(all_baud_rates, &info);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_api_error(request, "404 Not Found",
                              all_baud_rates ? "No servo answered at any baud rate"
                                             : "No servo answered at the bus baud rate");
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return send_api_error(request, "409 Conflict",
                              "More than one servo answered; connect only the servo to set up");
    }
    if (err == ESP_ERR_NOT_ALLOWED) {
        return send_api_error(request, "409 Conflict", bus_unavailable_message());
    }
    if (err != ESP_OK) {
        return send_api_error(request, "500 Internal Server Error", "Servo search failed");
    }
    return send_setup_servo(request, info);
}

static esp_err_t setup_apply_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    if (read_json_body(request, &root) != ESP_OK) {
        return send_api_error(request, "400 Bad Request", "Invalid setup request");
    }
    uint32_t values[4] = {};
    const char *keys[4] = {"id", "baud_rate_code", "new_id", "new_baud_rate_code"};
    const uint32_t maximums[4] = {servo::MAX_ID, servo::SERVO_EEPROM_BAUD_RATE_COUNT - 1,
                                  servo::MAX_ID, servo::SERVO_EEPROM_BAUD_RATE_COUNT - 1};
    for (size_t i = 0; i < 4; i++) {
        bool present = false;
        if (!get_optional_uint(root, keys[i], maximums[i], &present, &values[i]) || !present) {
            cJSON_Delete(root);
            return send_api_error(request, "400 Bad Request",
                                  "IDs must be 0-253 and baud rate codes 0-7");
        }
    }
    cJSON_Delete(root);

    servo::SetupServoInfo info{};
    const esp_err_t err = servo::setup_apply(
        static_cast<uint8_t>(values[0]), static_cast<uint8_t>(values[1]),
        static_cast<uint8_t>(values[2]), static_cast<uint8_t>(values[3]), &info);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_api_error(request, "404 Not Found",
                              "The servo no longer answers with that ID; search again");
    }
    if (err == ESP_ERR_NOT_ALLOWED) {
        return send_api_error(request, "409 Conflict", bus_unavailable_message());
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return send_api_error(request, "409 Conflict",
                              "More than one servo is connected; connect only the servo to set up");
    }
    if (err == ESP_ERR_INVALID_RESPONSE) {
        return send_api_error(request, "500 Internal Server Error",
                              "The servo did not keep the new values");
    }
    if (err != ESP_OK) {
        return send_api_error(request, "500 Internal Server Error",
                              "Writing the servo failed; search again to see its current state");
    }
    return send_setup_servo(request, info);
}

static esp_err_t send_history_chunk(void *context, const uint8_t *data, size_t length)
{
    return httpd_resp_send_chunk(static_cast<httpd_req_t *>(context),
                                 reinterpret_cast<const char *>(data), length);
}

static esp_err_t history_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/octet-stream");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    const esp_err_t err = telemetry_history::stream(now_ms, send_history_chunk, request);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Sending telemetry history failed: %s", esp_err_to_name(err));
        return err;
    }
    return httpd_resp_send_chunk(request, nullptr, 0);
}

static esp_err_t servo_torque_off_all_handler(httpd_req_t *request)
{
    const esp_err_t err = servo::disable_all_torque();
    if (err != ESP_OK) {
        return send_servo_command_error(request, err, "503 Service Unavailable",
                                        "Servo bus is not ready");
    }
    return send_servo_command_success(request);
}

static esp_err_t servo_position_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Servo command is too large"
                                        : "Invalid servo position request");
    }

    uint32_t value = 0;
    bool present = false;
    if (!get_optional_uint(root, "servo_id", servo::MAX_ID, &present, &value) || !present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "A valid servo ID is required");
    }
    const uint8_t servo_id = static_cast<uint8_t>(value);
    if (!get_optional_uint(root, "goal_position", servo::MAX_GOAL_POSITION, &present, &value) ||
        !present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request",
                              "Goal position must be 0 to 4095");
    }
    const uint16_t goal_position = static_cast<uint16_t>(value);
    if (!get_optional_uint(root, "speed", servo::MAX_GOAL_SPEED, &present, &value) || !present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Speed must be 0 to 4095");
    }
    const uint16_t speed = static_cast<uint16_t>(value);
    if (!get_optional_uint(root, "acceleration", servo::MAX_GOAL_ACCELERATION, &present,
                           &value) ||
        !present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request", "Acceleration must be 0 to 254");
    }
    const uint8_t acceleration = static_cast<uint8_t>(value);
    cJSON_Delete(root);

    err = servo::write_position(servo_id, goal_position, speed, acceleration);
    if (err != ESP_OK) {
        return send_servo_command_error(request, err, "409 Conflict",
                                        "Servo must be in position mode to accept a goal");
    }
    return send_servo_command_success(request);
}

static esp_err_t servo_speed_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Servo command is too large"
                                        : "Invalid servo speed request");
    }

    uint32_t servo_id_value = 0;
    int32_t speed_value = 0;
    bool servo_id_present = false;
    bool speed_present = false;
    if (!get_optional_uint(root, "servo_id", servo::MAX_ID, &servo_id_present,
                           &servo_id_value) ||
        !servo_id_present ||
        !get_optional_int(root, "speed", -servo::MAX_MOTOR_SPEED,
                          servo::MAX_MOTOR_SPEED, &speed_present, &speed_value) ||
        !speed_present) {
        cJSON_Delete(root);
        return send_api_error(request, "400 Bad Request",
                              "A valid servo ID and signed speed are required");
    }
    cJSON_Delete(root);

    err = servo::write_motor_speed(static_cast<uint8_t>(servo_id_value),
                                   static_cast<int16_t>(speed_value));
    if (err != ESP_OK) {
        return send_servo_command_error(
            request, err, "409 Conflict",
            "Servo must be in Constant speed or PWM mode to accept a speed command");
    }
    return send_servo_command_success(request);
}

static esp_err_t servo_step_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Servo command is too large"
                                        : "Invalid servo step request");
    }

    uint32_t servo_id_value = 0;
    int32_t step_count_value = 0;
    uint32_t speed_value = 0;
    uint32_t acceleration_value = 0;
    bool servo_id_present = false;
    bool step_count_present = false;
    bool speed_present = false;
    bool acceleration_present = false;
    if (!get_optional_uint(root, "servo_id", servo::MAX_ID, &servo_id_present,
                           &servo_id_value) ||
        !servo_id_present ||
        !get_optional_int(root, "step_count", -servo::MAX_STEP_COUNT,
                          servo::MAX_STEP_COUNT, &step_count_present,
                          &step_count_value) ||
        !step_count_present ||
        !get_optional_uint(root, "speed", servo::MAX_GOAL_SPEED, &speed_present,
                           &speed_value) ||
        !speed_present ||
        !get_optional_uint(root, "acceleration", servo::MAX_GOAL_ACCELERATION,
                           &acceleration_present, &acceleration_value) ||
        !acceleration_present) {
        cJSON_Delete(root);
        return send_api_error(
            request, "400 Bad Request",
            "A valid servo ID, step count, speed, and acceleration are required");
    }
    cJSON_Delete(root);

    err = servo::write_step(static_cast<uint8_t>(servo_id_value),
                            static_cast<int16_t>(step_count_value),
                            static_cast<uint16_t>(speed_value),
                            static_cast<uint8_t>(acceleration_value));
    if (err != ESP_OK) {
        return send_servo_command_error(
            request, err, "409 Conflict",
            "Step mode requires mode 3 and both angle limits set to 0");
    }
    return send_servo_command_success(request);
}

static void restart_work(void *)
{
    vTaskDelay(pdMS_TO_TICKS(750));
    ESP_LOGW(TAG, "Restarting device on request");
    esp_restart();
}

static esp_err_t restart_handler(httpd_req_t *request)
{
    if (restart_scheduled) {
        return send_api_error(request, "409 Conflict", "Device restart is already scheduled");
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "restart_scheduled", true);

    const esp_err_t err = httpd_queue_work(server, restart_work, nullptr);
    if (err != ESP_OK) {
        cJSON_Delete(response);
        ESP_LOGE(TAG, "Cannot schedule device restart: %s", esp_err_to_name(err));
        return send_api_error(request, "503 Service Unavailable", "Unable to schedule device restart");
    }
    restart_scheduled = true;
    return send_json_response(request, response);
}

static esp_err_t mode_handler(httpd_req_t *request)
{
    cJSON *root = nullptr;
    esp_err_t err = read_json_body(request, &root);
    if (err != ESP_OK) {
        const bool too_large = err == ESP_ERR_INVALID_SIZE;
        return send_api_error(request, too_large ? "413 Payload Too Large" : "400 Bad Request",
                              too_large ? "Mode request is too large" : "Invalid mode request");
    }
    const cJSON *mode_item = cJSON_GetObjectItemCaseSensitive(root, "mode");
    bus_mode::Mode mode = bus_mode::Mode::Normal;
    const bool valid = cJSON_IsString(mode_item) && bus_mode::parse_mode(mode_item->valuestring, &mode);
    cJSON_Delete(root);
    if (!valid) {
        return send_api_error(request, "400 Bad Request",
                              "Mode must be normal, passthrough or snoop");
    }

    if (mode != bus_mode::get_mode()) {
        err = bus_mode::set_mode(mode);
        queue_status_update();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Bus mode change failed: %s", esp_err_to_name(err));
            return send_api_error(request, "500 Internal Server Error", "Unable to change bus mode");
        }
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    if (!cJSON_AddBoolToObject(response, "ok", true) ||
        !cJSON_AddStringToObject(response, "mode", bus_mode::mode_name(bus_mode::get_mode()))) {
        cJSON_Delete(response);
        return ESP_ERR_NO_MEM;
    }
    return send_json_response(request, response);
}

static esp_err_t ota_fail(httpd_req_t *request, esp_ota_handle_t handle, const char *status,
                          const char *message)
{
    if (handle) {
        esp_ota_abort(handle);
    }
    ota_in_progress = false;
    ESP_LOGE(TAG, "Firmware update failed: %s", message);
    // The client may still be sending; close the connection after replying.
    httpd_resp_set_hdr(request, "Connection", "close");
    return send_api_error(request, status, message);
}

static esp_err_t ota_handler(httpd_req_t *request)
{
    if (ota_in_progress || restart_scheduled) {
        return send_api_error(request, "409 Conflict", "An update or restart is already in progress");
    }
    const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);
    if (!target) {
        return send_api_error(request, "500 Internal Server Error", "No update partition available");
    }
    const size_t total = request->content_len;
    if (total == 0) {
        return send_api_error(request, "400 Bad Request", "Firmware image is empty");
    }
    if (total > target->size) {
        httpd_resp_set_hdr(request, "Connection", "close");
        return send_api_error(request, "413 Payload Too Large", "Firmware image does not fit the update partition");
    }

    char *buffer = static_cast<char *>(malloc(OTA_CHUNK_SIZE));
    if (!buffer) {
        return send_api_error(request, "500 Internal Server Error", "Out of memory");
    }
    ota_in_progress = true;
    ESP_LOGI(TAG, "Receiving %u byte firmware into %s", static_cast<unsigned>(total), target->label);

    // Sequential writes erase flash as data arrives instead of all at once up front.
    esp_ota_handle_t handle = 0;
    esp_err_t err = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (err != ESP_OK) {
        free(buffer);
        return ota_fail(request, 0, "500 Internal Server Error", "Unable to start the update");
    }

    size_t received = 0;
    int idle_timeouts = 0;
    while (received < total) {
        const int length = httpd_req_recv(request, buffer, std::min(OTA_CHUNK_SIZE, total - received));
        if (length == HTTPD_SOCK_ERR_TIMEOUT) {
            // A vanished client would otherwise block the web server forever.
            if (++idle_timeouts >= OTA_MAX_IDLE_TIMEOUTS) {
                free(buffer);
                return ota_fail(request, handle, "408 Request Timeout", "Upload stalled");
            }
            continue;
        }
        idle_timeouts = 0;
        if (length <= 0) {
            free(buffer);
            return ota_fail(request, handle, "400 Bad Request", "Upload interrupted");
        }
        if (received == 0 && static_cast<uint8_t>(buffer[0]) != ESP_IMAGE_HEADER_MAGIC) {
            free(buffer);
            return ota_fail(request, handle, "400 Bad Request", "File is not an ESP32 application image");
        }
        if (esp_ota_write(handle, buffer, length) != ESP_OK) {
            free(buffer);
            return ota_fail(request, handle, "500 Internal Server Error", "Writing firmware failed");
        }
        received += length;
    }
    free(buffer);

    // Validates the image checksum, hash and target chip.
    err = esp_ota_end(handle);
    if (err != ESP_OK) {
        ota_in_progress = false;
        ESP_LOGE(TAG, "Firmware image rejected: %s", esp_err_to_name(err));
        return send_api_error(request, "400 Bad Request",
                              err == ESP_ERR_OTA_VALIDATE_FAILED ? "Firmware image is invalid or corrupt"
                                                                 : "Unable to finish the update");
    }
    esp_app_desc_t new_app = {};
    err = esp_ota_get_partition_description(target, &new_app);
    if (err != ESP_OK ||
        strncmp(new_app.project_name, esp_app_get_description()->project_name,
                sizeof(new_app.project_name)) != 0) {
        ota_in_progress = false;
        return send_api_error(request, "400 Bad Request", "Firmware is for a different project");
    }
    err = esp_ota_set_boot_partition(target);
    if (err != ESP_OK) {
        ota_in_progress = false;
        ESP_LOGE(TAG, "Cannot select new boot partition: %s", esp_err_to_name(err));
        return send_api_error(request, "500 Internal Server Error", "Unable to activate the new firmware");
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddStringToObject(response, "version", new_app.version);
    err = httpd_queue_work(server, restart_work, nullptr);
    if (err != ESP_OK) {
        cJSON_Delete(response);
        ota_in_progress = false;
        return send_api_error(request, "500 Internal Server Error",
                              "Firmware installed; restart the device to run it");
    }
    restart_scheduled = true;
    ESP_LOGW(TAG, "Firmware %s installed in %s; restarting", new_app.version, target->label);
    return send_json_response(request, response);
}

/* Replies to "log:<seq>" with a binary frame of packet log entries after seq. */
static esp_err_t send_packet_log_frame(httpd_req_t *request, const char *seq_text)
{
    constexpr size_t MAX_FRAME_SIZE = 4096;
    char *end = nullptr;
    const unsigned long since = strtoul(seq_text, &end, 10);
    if (*seq_text == '\0' || *end != '\0') {
        return send_text_frame(request, "{\"type\":\"error\",\"message\":\"invalid log request\"}");
    }
    auto *buffer = static_cast<uint8_t *>(malloc(MAX_FRAME_SIZE));
    if (!buffer) {
        return ESP_ERR_NO_MEM;
    }
    httpd_ws_frame_t frame = {};
    frame.type = HTTPD_WS_TYPE_BINARY;
    frame.payload = buffer;
    frame.len = packet_log::read(static_cast<uint32_t>(since), buffer, MAX_FRAME_SIZE);
    const esp_err_t err = httpd_ws_send_frame(request, &frame);
    free(buffer);
    return err;
}

static esp_err_t websocket_handler(httpd_req_t *request)
{
    if (request->method == HTTP_GET) {
        return ESP_OK;
    }

    httpd_ws_frame_t frame = {};
    esp_err_t err = httpd_ws_recv_frame(request, &frame, 0);
    if (err != ESP_OK) {
        return err;
    }
    if (frame.type != HTTPD_WS_TYPE_TEXT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (frame.len > MAX_WS_MESSAGE_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    char message[MAX_WS_MESSAGE_SIZE + 1] = {};
    frame.payload = reinterpret_cast<uint8_t *>(message);
    err = httpd_ws_recv_frame(request, &frame, MAX_WS_MESSAGE_SIZE);
    if (err != ESP_OK) {
        return err;
    }
    if (strcmp(message, "rescan") == 0) {
        err = servo::request_rescan();
        if (err == ESP_ERR_NOT_ALLOWED) {
            return send_text_frame(request,
                                   "{\"type\":\"error\",\"message\":\"servo bus is not under controller control\"}");
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Servo rescan request failed: %s", esp_err_to_name(err));
            return send_text_frame(request,
                                   "{\"type\":\"error\",\"message\":\"rescan unavailable\"}");
        }
        return send_text_frame(request, "{\"type\":\"rescan\",\"accepted\":true}");
    }
    if (strcmp(message, "ping") == 0) {
        return send_text_frame(request, "{\"type\":\"pong\"}");
    }
    if (strncmp(message, "eeprom:", 7) == 0) {
        const char *id_text = message + 7;
        if (*id_text == '\0') {
            return send_text_frame(request,
                                   "{\"type\":\"error\",\"message\":\"invalid EEPROM request\"}");
        }
        unsigned int servo_id = 0;
        for (const char *digit = id_text; *digit; digit++) {
            if (*digit < '0' || *digit > '9') {
                return send_text_frame(request,
                                       "{\"type\":\"error\",\"message\":\"invalid EEPROM request\"}");
            }
            servo_id = servo_id * 10 + static_cast<unsigned int>(*digit - '0');
            if (servo_id > servo::MAX_ID) {
                return send_text_frame(request,
                                       "{\"type\":\"error\",\"message\":\"invalid EEPROM request\"}");
            }
        }
        return send_eeprom_registers_frame(request, static_cast<uint8_t>(servo_id));
    }
    if (strncmp(message, "log:", 4) == 0) {
        return send_packet_log_frame(request, message + 4);
    }
    if (strcmp(message, "status") != 0) {
        return send_text_frame(request, "{\"type\":\"error\",\"message\":\"unsupported message\"}");
    }
    return send_status_frame(request);
}

 /* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 25;
    // Status payloads copy the full servo state array onto the handler stack.
    config.stack_size = 8192;
    config.max_open_sockets = MAX_OPEN_SOCKETS;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(err));
        return err;
    }

    httpd_uri_t index_uri = {};
    index_uri.uri = "/";
    index_uri.method = HTTP_GET;
    index_uri.handler = index_handler;
    err = httpd_register_uri_handler(server, &index_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Index route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t settings_page_uri = {};
    settings_page_uri.uri = "/settings";
    settings_page_uri.method = HTTP_GET;
    settings_page_uri.handler = index_handler;
    err = httpd_register_uri_handler(server, &settings_page_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Settings page route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servos_page_uri = {};
    servos_page_uri.uri = "/servos";
    servos_page_uri.method = HTTP_GET;
    servos_page_uri.handler = index_handler;
    err = httpd_register_uri_handler(server, &servos_page_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servos page route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_detail_page_uri = {};
    servo_detail_page_uri.uri = "/servos/*";
    servo_detail_page_uri.method = HTTP_GET;
    servo_detail_page_uri.handler = index_handler;
    err = httpd_register_uri_handler(server, &servo_detail_page_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo detail route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t mode_page_uri = {};
    mode_page_uri.uri = "/mode";
    mode_page_uri.method = HTTP_GET;
    mode_page_uri.handler = index_handler;
    err = httpd_register_uri_handler(server, &mode_page_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Mode page route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t favicon_uri = {};
    favicon_uri.uri = "/favicon.ico";
    favicon_uri.method = HTTP_GET;
    favicon_uri.handler = favicon_handler;
    err = httpd_register_uri_handler(server, &favicon_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Favicon route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t websocket_uri = {};
    websocket_uri.uri = "/ws";
    websocket_uri.method = HTTP_GET;
    websocket_uri.handler = websocket_handler;
    websocket_uri.is_websocket = true;
    err = httpd_register_uri_handler(server, &websocket_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "WebSocket route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t settings_get_uri = {};
    settings_get_uri.uri = "/api/settings";
    settings_get_uri.method = HTTP_GET;
    settings_get_uri.handler = settings_get_handler;
    err = httpd_register_uri_handler(server, &settings_get_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Settings GET route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t network_settings_uri = {};
    network_settings_uri.uri = "/api/settings/network";
    network_settings_uri.method = HTTP_POST;
    network_settings_uri.handler = settings_network_handler;
    err = httpd_register_uri_handler(server, &network_settings_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Network settings route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t display_settings_uri = {};
    display_settings_uri.uri = "/api/settings/display";
    display_settings_uri.method = HTTP_POST;
    display_settings_uri.handler = settings_display_handler;
    err = httpd_register_uri_handler(server, &display_settings_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Display settings route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_settings_uri = {};
    servo_settings_uri.uri = "/api/settings/servo";
    servo_settings_uri.method = HTTP_POST;
    servo_settings_uri.handler = settings_servo_handler;
    err = httpd_register_uri_handler(server, &servo_settings_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo settings route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_configuration_uri = {};
    servo_configuration_uri.uri = "/api/servos/config";
    servo_configuration_uri.method = HTTP_POST;
    servo_configuration_uri.handler = servo_configuration_handler;
    err = httpd_register_uri_handler(server, &servo_configuration_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo configuration route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_torque_uri = {};
    servo_torque_uri.uri = "/api/servos/torque";
    servo_torque_uri.method = HTTP_POST;
    servo_torque_uri.handler = servo_torque_handler;
    err = httpd_register_uri_handler(server, &servo_torque_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo torque route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t history_uri = {};
    history_uri.uri = "/api/servos/history";
    history_uri.method = HTTP_GET;
    history_uri.handler = history_handler;
    err = httpd_register_uri_handler(server, &history_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "History route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t setup_find_uri = {};
    setup_find_uri.uri = "/api/servos/setup/find";
    setup_find_uri.method = HTTP_POST;
    setup_find_uri.handler = setup_find_handler;
    httpd_uri_t setup_apply_uri = {};
    setup_apply_uri.uri = "/api/servos/setup/apply";
    setup_apply_uri.method = HTTP_POST;
    setup_apply_uri.handler = setup_apply_handler;
    for (const httpd_uri_t *uri : {&setup_find_uri, &setup_apply_uri}) {
        err = httpd_register_uri_handler(server, uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Setup route registration failed: %s", esp_err_to_name(err));
            httpd_stop(server);
            server = nullptr;
            return err;
        }
    }

    httpd_uri_t servo_torque_off_all_uri = {};
    servo_torque_off_all_uri.uri = "/api/servos/torque_off_all";
    servo_torque_off_all_uri.method = HTTP_POST;
    servo_torque_off_all_uri.handler = servo_torque_off_all_handler;
    err = httpd_register_uri_handler(server, &servo_torque_off_all_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Torque off route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_position_uri = {};
    servo_position_uri.uri = "/api/servos/position";
    servo_position_uri.method = HTTP_POST;
    servo_position_uri.handler = servo_position_handler;
    err = httpd_register_uri_handler(server, &servo_position_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo position route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_speed_uri = {};
    servo_speed_uri.uri = "/api/servos/speed";
    servo_speed_uri.method = HTTP_POST;
    servo_speed_uri.handler = servo_speed_handler;
    err = httpd_register_uri_handler(server, &servo_speed_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo speed route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t servo_step_uri = {};
    servo_step_uri.uri = "/api/servos/step";
    servo_step_uri.method = HTTP_POST;
    servo_step_uri.handler = servo_step_handler;
    err = httpd_register_uri_handler(server, &servo_step_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Servo step route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t mode_uri = {};
    mode_uri.uri = "/api/system/mode";
    mode_uri.method = HTTP_POST;
    mode_uri.handler = mode_handler;
    err = httpd_register_uri_handler(server, &mode_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Mode route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t ota_uri = {};
    ota_uri.uri = "/api/system/firmware";
    ota_uri.method = HTTP_POST;
    ota_uri.handler = ota_handler;
    err = httpd_register_uri_handler(server, &ota_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Firmware route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    httpd_uri_t restart_uri = {};
    restart_uri.uri = "/api/system/restart";
    restart_uri.method = HTTP_POST;
    restart_uri.handler = restart_handler;
    err = httpd_register_uri_handler(server, &restart_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Restart route registration failed: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    err = servo::set_telemetry_update_callback(queue_status_update);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register servo telemetry updates: %s", esp_err_to_name(err));
        httpd_stop(server);
        server = nullptr;
        return err;
    }

    ESP_LOGI(TAG, "HTTP server started on port %d", config.server_port);
    return ESP_OK;
}

}