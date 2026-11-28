#include "web_server.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include <cJSON.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "idle_manager.h"
#include "servo.h"
#include "wifi.h"

namespace web_server {

static constexpr char TAG[] = "web_server";
static constexpr size_t MAX_WS_MESSAGE_SIZE = 16;
static constexpr size_t MAX_SETTINGS_BODY_SIZE = 1024;
static httpd_handle_t server = nullptr;
static bool restart_scheduled = false;

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t favicon_ico_start[] asm("_binary_favicon_ico_start");
extern const uint8_t favicon_ico_end[] asm("_binary_favicon_ico_end");

 /* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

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
    esp_err_t err = wifi::get_settings(&wifi_settings);
    if (err == ESP_OK) {
        err = idle_manager::get_timeout(&idle_timeout_seconds, &idle_timeout_saved,
                                        &idle_timeout_default_seconds);
    }
    if (err == ESP_OK) {
        err = servo::get_baud_rate(&servo_baud_rate, &servo_baud_rate_saved,
                                   &servo_baud_rate_default);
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
    cJSON_AddBoolToObject(root, "servo_baud_rate_saved", servo_baud_rate_saved);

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
    if (cJSON_IsTrue(use_default)) {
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
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGE(TAG, "Servo baud rate save failed: %s", esp_err_to_name(err));
        return send_api_error(request, invalid ? "400 Bad Request" : "500 Internal Server Error",
                              invalid ? "Unsupported servo baud rate" : "Unable to save servo baud rate");
    }

    cJSON *response = cJSON_CreateObject();
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "restart_required", false);
    return send_json_response(request, response);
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
    if (strcmp(message, "status") != 0) {
        return send_text_frame(request, "{\"type\":\"error\",\"message\":\"unsupported message\"}");
    }

    char response[112] = {};
    const uint64_t uptime_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    const uint32_t free_heap_bytes = esp_get_free_heap_size();
    snprintf(response, sizeof(response),
             "{\"type\":\"status\",\"uptime_ms\":%" PRIu64 ",\"free_heap_bytes\":%" PRIu32 "}",
             uptime_ms, free_heap_bytes);
    return send_text_frame(request, response);
}

 /* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 9;
    config.max_open_sockets = 4;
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

    ESP_LOGI(TAG, "HTTP server started on port %d", config.server_port);
    return ESP_OK;
}

}