#include "web_server.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>

namespace web_server {

static constexpr char TAG[] = "web_server";
static constexpr size_t MAX_WS_MESSAGE_SIZE = 16;
static httpd_handle_t server = nullptr;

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
    config.max_uri_handlers = 3;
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

    ESP_LOGI(TAG, "HTTP server started on port %d", config.server_port);
    return ESP_OK;
}

}