#pragma once

#include <esp_err.h>

namespace wifi {

struct Settings {
	char mode[4];
	char sta_ssid[33];
	char ap_ssid[33];
	char ap_subnet[20];
	char mdns_hostname[64];
	bool sta_password_configured;
	bool ap_password_configured;
};

esp_err_t init(void);
esp_err_t get_settings(Settings *settings);
esp_err_t save_settings(const Settings *settings, const char *sta_password, const char *ap_password);
/* Save the other Wi-Fi mode (access point <-> station) and restart to apply it.
 * Only returns on failure. */
esp_err_t toggle_mode_and_restart(void);

}
