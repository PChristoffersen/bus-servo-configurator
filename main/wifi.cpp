#include "wifi.h"

#include <cstdio>
#include <cstring>

#include <sdkconfig.h>
#include <esp_check.h>
#include <esp_console.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <mdns.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <argtable3/argtable3.h>

#include "console.h"
#include "display.h"
#include "status_led.h"

namespace wifi {

static constexpr char TAG[] = "wifi";
static constexpr char NVS_NAMESPACE[] = "wifi";
static constexpr char AP_SUBNET_KEY[] = "ap.subnet";
static constexpr char MDNS_HOSTNAME_KEY[] = "mdns.hostname";
static char active_ssid[33] = {};
static bool station_mode_active = false;

 /* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static void show_wifi_status(const char *status, status_led::WifiStatus led_status,
                             const esp_ip4_addr_t *ip = nullptr)
{
    const esp_err_t led_err = status_led::set_wifi_status(led_status);
    if (led_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update Wi-Fi LED: %s", esp_err_to_name(led_err));
    }

    char address[16] = {};
    if (ip) {
        snprintf(address, sizeof(address), IPSTR, IP2STR(ip));
    }
    char status_line[32] = {};
    if (station_mode_active) {
        wifi_ap_record_t ap_info = {};
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            snprintf(status_line, sizeof(status_line), "%s %ddBm", status, ap_info.rssi);
        }
    }
    if (status_line[0] == '\0') {
        snprintf(status_line, sizeof(status_line), "%s", status);
    }
    const esp_err_t err = display::show_status(status_line, active_ssid, address,
                                                 !station_mode_active);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update display: %s", esp_err_to_name(err));
    }
}

static void event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Disconnected from access point; reconnecting");
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Reconnect failed: %s", esp_err_to_name(err));
            show_wifi_status("STA DISCONNECTED", status_led::WifiStatus::Error);
        } else {
            show_wifi_status("STA CONNECTING", status_led::WifiStatus::Connecting);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const auto *event = static_cast<const ip_event_got_ip_t *>(event_data);
        ESP_LOGI(TAG, "Station got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        show_wifi_status("STA CONNECTED", status_led::WifiStatus::Station, &event->ip_info.ip);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {
        show_wifi_status("STA NO IP", status_led::WifiStatus::Connecting);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_START) {
        esp_netif_ip_info_t info = {};
        const esp_err_t err = esp_netif_get_ip_info(static_cast<esp_netif_t *>(arg), &info);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Cannot get AP address: %s", esp_err_to_name(err));
            show_wifi_status("AP READY", status_led::WifiStatus::AccessPoint);
        } else {
            show_wifi_status("AP READY", status_led::WifiStatus::AccessPoint, &info.ip);
        }
    } else if (event_base == WIFI_EVENT &&
               (event_id == WIFI_EVENT_AP_STOP || event_id == WIFI_EVENT_STA_STOP)) {
        show_wifi_status("WIFI STOPPED", status_led::WifiStatus::Error);
    }
}

static void ap_start_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    auto *ap_netif = static_cast<esp_netif_t *>(arg);
    esp_err_t err = esp_netif_dhcps_start(ap_netif);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start AP DHCP server: %s", esp_err_to_name(err));
    }
}

static esp_err_t read_setting(nvs_handle_t handle, const char *key, char *value, size_t size)
{
    size_t length = size;
    return nvs_get_str(handle, key, value, &length);
}

static esp_err_t read_setting_or_default(nvs_handle_t handle, const char *key, char *value,
                                         size_t size, const char *default_value)
{
    const esp_err_t err = read_setting(handle, key, value, size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        snprintf(value, size, "%s", default_value);
        return ESP_OK;
    }
    return err;
}

static esp_err_t nvs_string_exists(nvs_handle_t handle, const char *key, bool *exists)
{
    size_t length = 0;
    const esp_err_t err = nvs_get_str(handle, key, nullptr, &length);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *exists = false;
        return ESP_OK;
    }
    if (err == ESP_OK) {
        *exists = true;
        return ESP_OK;
    }
    return err;
}

static bool is_valid_mdns_hostname(const char *hostname)
{
    const size_t length = strlen(hostname);
    if (length == 0 || length > 63 || hostname[0] == '-' || hostname[length - 1] == '-') {
        return false;
    }

    for (size_t i = 0; i < length; ++i) {
        const char character = hostname[i];
        if (!((character >= 'a' && character <= 'z') ||
              (character >= 'A' && character <= 'Z') ||
              (character >= '0' && character <= '9') ||
              character == '-')) {
            return false;
        }
    }
    return true;
}

static esp_err_t parse_ap_subnet(const char *cidr, esp_netif_ip_info_t *ip_info)
{
    const char *slash = strchr(cidr, '/');
    if (!slash || strchr(slash + 1, '/') || slash == cidr) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t address_length = slash - cidr;
    if (address_length >= 16 || slash[1] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    char address[16] = {};
    memcpy(address, cidr, address_length);
    uint32_t prefix = 0;
    for (const char *digit = slash + 1; *digit; ++digit) {
        if (*digit < '0' || *digit > '9') {
            return ESP_ERR_INVALID_ARG;
        }
        prefix = prefix * 10 + (*digit - '0');
        if (prefix > 30) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (prefix == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_ip4_addr_t network_addr = {};
    if (esp_netif_str_to_ip4(address, &network_addr) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t mask = UINT32_MAX << (32 - prefix);
    const uint32_t network = esp_netif_htonl(network_addr.addr);
    if ((network & ~mask) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    ip_info->ip.addr = esp_netif_htonl(network + 1);
    ip_info->gw = ip_info->ip;
    ip_info->netmask.addr = esp_netif_htonl(mask);
    return ESP_OK;
}

static esp_err_t save_setting(const char *key, const char *value)
{
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, key, value);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    if (nvs) {
        nvs_close(nvs);
    }
    return err;
}

static esp_err_t init_mdns(const char *hostname)
{
    ESP_RETURN_ON_ERROR(mdns_init(), TAG, "mDNS initialization failed");
    ESP_RETURN_ON_ERROR(mdns_hostname_set(hostname), TAG, "mDNS hostname setup failed");
    ESP_RETURN_ON_ERROR(mdns_instance_name_set("Bus Servo Configurator"), TAG, "mDNS instance name setup failed");
    ESP_LOGI(TAG, "mDNS hostname: %s.local", hostname);
    return ESP_OK;
}

static void report_wifi_setting_saved(void)
{
    printf("Wi-Fi setting saved; restart the device to apply it\n");
}

static esp_err_t init_wifi(void)
{
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    const bool nvs_available = err == ESP_OK;
    if (!nvs_available && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Cannot open Wi-Fi settings in NVS: %s", esp_err_to_name(err));
        return err;
    }

    char mode[sizeof("sta")] = "ap";
    char ssid[33] = {};
    char password[65] = {};
    char ap_subnet[20] = {};
    char mdns_hostname[64] = {};
    const size_t default_hostname_length = strlen(CONFIG_WIFI_MDNS_DEFAULT_HOSTNAME);
    if (default_hostname_length >= sizeof(mdns_hostname)) {
        if (nvs_available) {
            nvs_close(nvs);
        }
        ESP_LOGE(TAG, "Default mDNS hostname must be at most 63 characters");
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(mdns_hostname, CONFIG_WIFI_MDNS_DEFAULT_HOSTNAME, default_hostname_length + 1);
    if (!is_valid_mdns_hostname(mdns_hostname)) {
        if (nvs_available) {
            nvs_close(nvs);
        }
        ESP_LOGE(TAG, "Default mDNS hostname is not a valid DNS label");
        return ESP_ERR_INVALID_ARG;
    }

    if (nvs_available) {
        err = read_setting(nvs, "mode", mode, sizeof(mode));
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        if (err == ESP_OK) {
            err = read_setting(nvs, MDNS_HOSTNAME_KEY, mdns_hostname, sizeof(mdns_hostname));
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            } else if (err == ESP_OK && mdns_hostname[0] == '\0') {
                memcpy(mdns_hostname, CONFIG_WIFI_MDNS_DEFAULT_HOSTNAME, default_hostname_length + 1);
            }
        }
    } else {
        err = ESP_OK;
    }

    const bool station_mode = strcmp(mode, "sta") == 0;
    const bool access_point_mode = strcmp(mode, "ap") == 0;
    if (err == ESP_OK) {
        if (station_mode) {
            err = read_setting(nvs, "sta.ssid", ssid, sizeof(ssid));
            if (err == ESP_OK) {
                err = read_setting(nvs, "sta.password", password, sizeof(password));
            }
        } else if (access_point_mode) {
            if (nvs_available) {
                err = read_setting(nvs, "ap.ssid", ssid, sizeof(ssid));
            }
            if (!nvs_available || err == ESP_ERR_NVS_NOT_FOUND) {
                if (strlen(CONFIG_WIFI_AP_DEFAULT_SSID) >= sizeof(ssid)) {
                    err = ESP_ERR_INVALID_SIZE;
                } else {
                    memcpy(ssid, CONFIG_WIFI_AP_DEFAULT_SSID, strlen(CONFIG_WIFI_AP_DEFAULT_SSID) + 1);
                    err = ESP_OK;
                }
            }
            if (err == ESP_OK) {
                if (nvs_available) {
                    err = read_setting(nvs, "ap.password", password, sizeof(password));
                }
                if (!nvs_available || err == ESP_ERR_NVS_NOT_FOUND) {
                    if (strlen(CONFIG_WIFI_AP_DEFAULT_PASSWORD) >= sizeof(password)) {
                        err = ESP_ERR_INVALID_SIZE;
                    } else {
                        memcpy(password, CONFIG_WIFI_AP_DEFAULT_PASSWORD, strlen(CONFIG_WIFI_AP_DEFAULT_PASSWORD) + 1);
                        err = ESP_OK;
                    }
                }
            }
        }
        if (err == ESP_OK && access_point_mode && nvs_available) {
            err = read_setting(nvs, AP_SUBNET_KEY, ap_subnet, sizeof(ap_subnet));
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
        }
    }
    if (nvs_available) {
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        if (err != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGE(TAG, "Cannot read Wi-Fi or mDNS settings from NVS: %s", esp_err_to_name(err));
        }
        return err;
    }

    if (!is_valid_mdns_hostname(mdns_hostname)) {
        ESP_LOGE(TAG, "NVS setting wifi/%s is not a valid DNS label", MDNS_HOSTNAME_KEY);
        return ESP_ERR_INVALID_ARG;
    }
    if (!station_mode && !access_point_mode) {
        ESP_LOGE(TAG, "Invalid NVS setting wifi/mode='%s'; expected 'sta' or 'ap'", mode);
        return ESP_ERR_INVALID_ARG;
    }
    if (ssid[0] == '\0') {
        ESP_LOGE(TAG, "NVS setting wifi/ssid must not be empty");
        return ESP_ERR_INVALID_ARG;
    }
    if (access_point_mode && (strlen(password) < 8 || strlen(password) > 63)) {
        ESP_LOGE(TAG, "AP password must be 8 to 63 characters");
        return ESP_ERR_INVALID_ARG;
    }

    snprintf(active_ssid, sizeof(active_ssid), "%s", ssid);
    station_mode_active = station_mode;

    esp_netif_ip_info_t ap_ip_info = {};
    if (access_point_mode && ap_subnet[0] != '\0') {
        ESP_RETURN_ON_ERROR(parse_ap_subnet(ap_subnet, &ap_ip_info), TAG, "Invalid AP subnet in NVS");
    }

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "Network interface init failed");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Default event loop creation failed");

    esp_netif_t *ap_netif = nullptr;
    if (station_mode) {
        esp_netif_create_default_wifi_sta();
    } else {
        ap_netif = esp_netif_create_default_wifi_ap();
        if (ap_subnet[0] != '\0') {
            ESP_RETURN_ON_ERROR(esp_netif_dhcps_stop(ap_netif), TAG, "Failed to stop AP DHCP server");
            ESP_RETURN_ON_ERROR(esp_netif_set_ip_info(ap_netif, &ap_ip_info), TAG, "Failed to set AP IP configuration");
            ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_START, ap_start_handler, ap_netif),
                                TAG, "AP DHCP start handler registration failed");
        }
    }

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_config), TAG, "Wi-Fi driver init failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi storage setup failed");
    ESP_RETURN_ON_ERROR(init_mdns(mdns_hostname), TAG, "mDNS initialization failed");

    wifi_config_t config = {};
    if (station_mode) {
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, event_handler, nullptr),
                            TAG, "Wi-Fi disconnect handler registration failed");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, nullptr),
                            TAG, "IP handler registration failed");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, event_handler, nullptr),
                            TAG, "Lost IP handler registration failed");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_STOP, event_handler, nullptr),
                            TAG, "Station stop handler registration failed");
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Station mode setup failed");

        memcpy(config.sta.ssid, ssid, strlen(ssid));
        memcpy(config.sta.password, password, strlen(password));
        // Scan every channel and join the strongest access point; the default fast
        // scan takes the first match, which can be a distant mesh node.
        config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "Station configuration failed");
        show_wifi_status("STA CONNECTING", status_led::WifiStatus::Connecting);
        ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
        ESP_RETURN_ON_ERROR(esp_wifi_connect(), TAG, "Station connection start failed");
        ESP_LOGI(TAG, "Started in station mode");
    } else {
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_START, event_handler, ap_netif),
                            TAG, "AP start handler registration failed");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STOP, event_handler, nullptr),
                            TAG, "AP stop handler registration failed");
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "Access point mode setup failed");

        memcpy(config.ap.ssid, ssid, strlen(ssid));
        memcpy(config.ap.password, password, strlen(password));
        config.ap.ssid_len = strlen(ssid);
        config.ap.channel = 1;
        config.ap.max_connection = 4;
        config.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &config), TAG, "Access point configuration failed");
        ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start failed");
        ESP_LOGI(TAG, "Started access point");
    }

    return ESP_OK;
}

 /* --------------------------------------------------------------------------------
 * Commands
 * -------------------------------------------------------------------------------- */

static void *mode_argtable[2] = {};

static int set_wifi_mode(int argc, char **argv)
{
    struct arg_str *mode = static_cast<arg_str *>(mode_argtable[0]);
    struct arg_end *end = static_cast<struct arg_end *>(mode_argtable[1]);

    int nerrors = arg_parse(argc, argv, mode_argtable);
    if (nerrors != 0) {
        arg_print_errors(stderr, end, "wifi_mode");
        return 1;
    }

    const char *mode_str = mode->sval[0];
    if (strcmp(mode_str, "sta") != 0 && strcmp(mode_str, "ap") != 0) {
        printf("Invalid mode: %s. Use 'sta' or 'ap'.\n", mode_str);
        return 1;
    }

    esp_err_t err = save_setting("mode", mode_str);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save Wi-Fi mode: %s", esp_err_to_name(err));
        return 1;
    }

    report_wifi_setting_saved();
    return 0;
}

static void *credentials_argtable[4] = {};

static int set_wifi_credentials(int argc, char **argv)
{
    struct arg_str *mode = static_cast<arg_str *>(credentials_argtable[0]);
    struct arg_str *ssid = static_cast<arg_str *>(credentials_argtable[1]);
    struct arg_str *password = static_cast<arg_str *>(credentials_argtable[2]);
    struct arg_end *end = static_cast<struct arg_end *>(credentials_argtable[3]);

    int nerrors = arg_parse(argc, argv, credentials_argtable);
    if (nerrors != 0) {
        arg_print_errors(stderr, end, "wifi_credentials");
        return 1;
    }

    const char *mode_str = mode->sval[0];
    const char *ssid_str = ssid->sval[0];
    const char *password_str = password->sval[0];

    const bool station_mode = strcmp(mode_str, "sta") == 0;
    const bool access_point_mode = strcmp(mode_str, "ap") == 0;
    const size_t ssid_length = strlen(ssid_str);
    const size_t password_length = strlen(password_str);
    if ((!station_mode && !access_point_mode) || ssid_length == 0 || ssid_length > 32 ||
        password_length > 63 || (access_point_mode && password_length < 8)) {
        printf("Invalid settings: use sta/ap, a 1-32 character SSID, and an AP password of 8-63 characters\n");
        return 1;
    }

    const char *ssid_key = station_mode ? "sta.ssid" : "ap.ssid";
    const char *password_key = station_mode ? "sta.password" : "ap.password";
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, ssid_key, ssid_str);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, password_key, password_str);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    if (nvs) {
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save Wi-Fi credentials: %s", esp_err_to_name(err));
        return 1;
    }

    report_wifi_setting_saved();
    return 0;
}

static void *subnet_argtable[2] = {};

static int set_ap_subnet(int argc, char **argv)
{
    struct arg_str *subnet = static_cast<arg_str *>(subnet_argtable[0]);
    struct arg_end *end = static_cast<struct arg_end *>(subnet_argtable[1]);

    int nerrors = arg_parse(argc, argv, subnet_argtable);
    if (nerrors != 0) {
        arg_print_errors(stderr, end, "wifi_ap_subnet");
        return 1;
    }

    const char *subnet_str = subnet->sval[0];
    esp_netif_ip_info_t ip_info = {};
    if (subnet_str[0] != '\0' && parse_ap_subnet(subnet_str, &ip_info) != ESP_OK) {
        printf("Invalid subnet; use a network CIDR with prefix /1 through /30, e.g. 192.168.10.0/24\n");
        return 1;
    }

    esp_err_t err = save_setting(AP_SUBNET_KEY, subnet_str);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save AP subnet: %s", esp_err_to_name(err));
        return 1;
    }

    report_wifi_setting_saved();
    return 0;
}

static void *hostname_argtable[2] = {};

static int set_mdns_hostname(int argc, char **argv)
{
    struct arg_str *hostname = static_cast<arg_str *>(hostname_argtable[0]);
    struct arg_end *end = static_cast<struct arg_end *>(hostname_argtable[1]);

    int nerrors = arg_parse(argc, argv, hostname_argtable);
    if (nerrors != 0) {
        arg_print_errors(stderr, end, "wifi_hostname");
        return 1;
    }

    const char *hostname_str = hostname->sval[0];
    if (hostname_str[0] != '\0' && !is_valid_mdns_hostname(hostname_str)) {
        printf("Invalid hostname; use a 1-63 character DNS label containing only letters, digits, or hyphens\n");
        return 1;
    }

    esp_err_t err = save_setting(MDNS_HOSTNAME_KEY, hostname_str);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save mDNS hostname: %s", esp_err_to_name(err));
        return 1;
    }

    report_wifi_setting_saved();
    return 0;
}


static esp_err_t register_commands(void)
{
    mode_argtable[0] = arg_str1(NULL, NULL, "<sta|ap>", "Wi-Fi mode");
    mode_argtable[1] = arg_end(1);
    credentials_argtable[0] = arg_str1(NULL, NULL, "<sta|ap>", "Wi-Fi mode");
    credentials_argtable[1] = arg_str1(NULL, NULL, "<ssid>", "Network SSID");
    credentials_argtable[2] = arg_str1(NULL, NULL, "<password>", "Network password");
    credentials_argtable[3] = arg_end(3);
    subnet_argtable[0] = arg_str1(NULL, NULL, "<network/prefix|empty>", "AP subnet in CIDR notation");
    subnet_argtable[1] = arg_end(1);
    hostname_argtable[0] = arg_str1(NULL, NULL, "<hostname|empty>", "mDNS hostname");
    hostname_argtable[1] = arg_end(1);

    esp_console_cmd_t mode_cmd = {
        .command = "wifi_mode",
        .help = "Save station or access-point mode; restart to apply",
        .hint = nullptr,
        .func = &set_wifi_mode,
        .argtable = mode_argtable,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&mode_cmd), TAG, "Failed to register wifi_mode command");

    esp_console_cmd_t credentials_cmd = {
        .command = "wifi_credentials",
        .help = "Save station or access-point SSID/password; restart to apply",
        .hint = nullptr,
        .func = &set_wifi_credentials,
        .argtable = credentials_argtable,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&credentials_cmd), TAG, "Failed to register wifi_credentials command");

    esp_console_cmd_t subnet_cmd = {
        .command = "wifi_ap_subnet",
        .help = "Save the AP IPv4 subnet; restart to apply (empty restores ESP-IDF default)",
        .hint = nullptr,
        .func = &set_ap_subnet,
        .argtable = subnet_argtable,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&subnet_cmd), TAG, "Failed to register wifi_ap_subnet command");

    esp_console_cmd_t hostname_cmd = {
        .command = "wifi_hostname",
        .help = "Save the mDNS hostname; restart to apply (empty restores Kconfig default)",
        .hint = nullptr,
        .func = &set_mdns_hostname,
        .argtable = hostname_argtable,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&hostname_cmd), TAG, "Failed to register wifi_hostname command");
    return ESP_OK;
}

 /* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    ESP_RETURN_ON_ERROR(console::add_commands(register_commands), TAG,
                        "Wi-Fi command registration failed");
    const esp_err_t err = init_wifi();
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Wi-Fi settings are incomplete; Wi-Fi is disabled until configured from the console");
        show_wifi_status("WIFI NOT CONFIGURED", status_led::WifiStatus::Error);
        return ESP_OK;
    }
    return err;
}

esp_err_t get_settings(Settings *settings)
{
    if (!settings) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(settings, 0, sizeof(*settings));
    snprintf(settings->mode, sizeof(settings->mode), "ap");
    snprintf(settings->ap_ssid, sizeof(settings->ap_ssid), "%s", CONFIG_WIFI_AP_DEFAULT_SSID);
    snprintf(settings->mdns_hostname, sizeof(settings->mdns_hostname), "%s", CONFIG_WIFI_MDNS_DEFAULT_HOSTNAME);
    settings->ap_password_configured = strlen(CONFIG_WIFI_AP_DEFAULT_PASSWORD) >= 8 &&
                                       strlen(CONFIG_WIFI_AP_DEFAULT_PASSWORD) <= 63;

    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    err = read_setting_or_default(nvs, "mode", settings->mode, sizeof(settings->mode), "ap");
    if (err == ESP_OK) {
        err = read_setting_or_default(nvs, "sta.ssid", settings->sta_ssid, sizeof(settings->sta_ssid), "");
    }
    if (err == ESP_OK) {
        err = read_setting_or_default(nvs, "ap.ssid", settings->ap_ssid, sizeof(settings->ap_ssid),
                                      CONFIG_WIFI_AP_DEFAULT_SSID);
    }
    if (err == ESP_OK) {
        err = read_setting_or_default(nvs, AP_SUBNET_KEY, settings->ap_subnet, sizeof(settings->ap_subnet), "");
    }
    if (err == ESP_OK) {
        err = read_setting_or_default(nvs, MDNS_HOSTNAME_KEY, settings->mdns_hostname,
                                      sizeof(settings->mdns_hostname), CONFIG_WIFI_MDNS_DEFAULT_HOSTNAME);
    }
    if (err == ESP_OK && settings->mdns_hostname[0] == '\0') {
        snprintf(settings->mdns_hostname, sizeof(settings->mdns_hostname), "%s", CONFIG_WIFI_MDNS_DEFAULT_HOSTNAME);
    }
    if (err == ESP_OK) {
        err = nvs_string_exists(nvs, "sta.password", &settings->sta_password_configured);
    }
    if (err == ESP_OK) {
        bool saved_ap_password = false;
        err = nvs_string_exists(nvs, "ap.password", &saved_ap_password);
        settings->ap_password_configured = saved_ap_password || settings->ap_password_configured;
    }
    nvs_close(nvs);
    return err;
}

esp_err_t save_settings(const Settings *settings, const char *sta_password, const char *ap_password)
{
    if (!settings) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t mode_length = strnlen(settings->mode, sizeof(settings->mode));
    const size_t sta_ssid_length = strnlen(settings->sta_ssid, sizeof(settings->sta_ssid));
    const size_t ap_ssid_length = strnlen(settings->ap_ssid, sizeof(settings->ap_ssid));
    const size_t subnet_length = strnlen(settings->ap_subnet, sizeof(settings->ap_subnet));
    const size_t hostname_length = strnlen(settings->mdns_hostname, sizeof(settings->mdns_hostname));
    if (mode_length == sizeof(settings->mode) || sta_ssid_length == sizeof(settings->sta_ssid) ||
        ap_ssid_length == sizeof(settings->ap_ssid) || subnet_length == sizeof(settings->ap_subnet) ||
        hostname_length == sizeof(settings->mdns_hostname)) {
        return ESP_ERR_INVALID_SIZE;
    }

    const bool station_mode = strcmp(settings->mode, "sta") == 0;
    const bool access_point_mode = strcmp(settings->mode, "ap") == 0;
    if ((!station_mode && !access_point_mode) || (station_mode && sta_ssid_length == 0) ||
        (access_point_mode && ap_ssid_length == 0) || (hostname_length > 0 && !is_valid_mdns_hostname(settings->mdns_hostname))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (subnet_length > 0) {
        esp_netif_ip_info_t ip_info = {};
        if (parse_ap_subnet(settings->ap_subnet, &ip_info) != ESP_OK) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (sta_password && strlen(sta_password) > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ap_password && ap_password[0] != '\0' &&
        (strlen(ap_password) < 8 || strlen(ap_password) > 63)) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }

    bool sta_password_exists = false;
    bool ap_password_exists = false;
    err = nvs_string_exists(nvs, "sta.password", &sta_password_exists);
    if (err == ESP_OK) {
        err = nvs_string_exists(nvs, "ap.password", &ap_password_exists);
    }
    if (err == ESP_OK && station_mode && !sta_password && !sta_password_exists) {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK && access_point_mode && !ap_password_exists && !ap_password &&
        (strlen(CONFIG_WIFI_AP_DEFAULT_PASSWORD) < 8 || strlen(CONFIG_WIFI_AP_DEFAULT_PASSWORD) > 63)) {
        err = ESP_ERR_INVALID_ARG;
    }

    if (err == ESP_OK) err = nvs_set_str(nvs, "mode", settings->mode);
    if (err == ESP_OK) err = nvs_set_str(nvs, "sta.ssid", settings->sta_ssid);
    if (err == ESP_OK) err = nvs_set_str(nvs, "ap.ssid", settings->ap_ssid);
    if (err == ESP_OK) err = nvs_set_str(nvs, AP_SUBNET_KEY, settings->ap_subnet);
    if (err == ESP_OK) err = nvs_set_str(nvs, MDNS_HOSTNAME_KEY, settings->mdns_hostname);
    if (err == ESP_OK && sta_password) err = nvs_set_str(nvs, "sta.password", sta_password);
    if (err == ESP_OK && ap_password && ap_password[0] != '\0') {
        err = nvs_set_str(nvs, "ap.password", ap_password);
    }
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t toggle_mode_and_restart(void)
{
    char mode[sizeof("sta")] = "ap";
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        err = read_setting(nvs, "mode", mode, sizeof(mode));
        nvs_close(nvs);
    }
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        return err;
    }

    // Unconfigured station mode shows WIFI NOT CONFIGURED; another long press returns to AP.
    const char *next_mode = strcmp(mode, "sta") == 0 ? "ap" : "sta";
    ESP_RETURN_ON_ERROR(save_setting("mode", next_mode), TAG, "Failed to save Wi-Fi mode");
    ESP_LOGW(TAG, "Wi-Fi mode switched to %s; restarting", next_mode);
    display::show_status(strcmp(next_mode, "ap") == 0 ? "SWITCHING TO AP" : "SWITCHING TO STA", "", "");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
}

}
