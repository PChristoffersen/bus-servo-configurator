#include "bus_mode.h"

#include <algorithm>
#include <atomic>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sdkconfig.h>
#include <esp_check.h>
#include <esp_console.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <nvs.h>

#include "board.h"
#include "console.h"
#include "display.h"
#include "idle_manager.h"
#include "servo.h"
#include "status_led.h"

namespace bus_mode {

/* --------------------------------------------------------------------------------
 * Private
 * -------------------------------------------------------------------------------- */

static constexpr char TAG[] = "bus_mode";
static constexpr char NVS_NAMESPACE[] = "bus_mode";
static constexpr char MODE_KEY[] = "mode";
static SemaphoreHandle_t mutex = nullptr;
static std::atomic<Mode> current_mode{Mode::Normal};
// False between init() and restore_saved_mode() when booting into a saved
// non-normal mode: the bus is claimed (servo::init) but nothing is running yet.
static bool mode_entered = true;

static bool is_valid_mode(uint8_t value)
{
    return value <= static_cast<uint8_t>(Mode::Snoop);
}

static Mode load_saved_mode(void)
{
    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return Mode::Normal;
    }
    uint8_t value = 0;
    const esp_err_t err = nvs_get_u8(handle, MODE_KEY, &value);
    nvs_close(handle);
    return err == ESP_OK && is_valid_mode(value) ? static_cast<Mode>(value) : Mode::Normal;
}

static void save_mode(Mode mode)
{
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_u8(handle, MODE_KEY, static_cast<uint8_t>(mode));
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    // The mode change itself succeeded; only the restart behaviour is affected.
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to save bus mode: %s", esp_err_to_name(err));
    }
}

static void update_indicators(Mode mode)
{
    // Wake the display and LEDs so the new mode is visible; no-op before idle_manager::init().
    idle_manager::notify_activity();
    static constexpr const char *DISPLAY_LABELS[] = {"NORMAL", "PASSTHROUGH", "SNOOP"};
    const esp_err_t display_err = display::show_mode(DISPLAY_LABELS[static_cast<uint8_t>(mode)]);
    if (display_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to show mode on display: %s", esp_err_to_name(display_err));
    }

    status_led::ModeLed led = status_led::ModeLed::Off;
    if (mode == Mode::Passthrough) led = status_led::ModeLed::Passthrough;
    if (mode == Mode::Snoop) led = status_led::ModeLed::Snoop;
    const esp_err_t err = status_led::set_mode_led(led);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update mode LED: %s", esp_err_to_name(err));
    }
}

static void apply_mode(Mode mode)
{
    current_mode = mode;
    update_indicators(mode);
    save_mode(mode);
}

static esp_err_t enter_passthrough_locked(void)
{
    uint32_t baud_rate = 0;
    ESP_RETURN_ON_ERROR(servo::claim_bus(&baud_rate), TAG, "Cannot claim servo bus");
    const uint32_t console_baud = console_baud_rate(baud_rate);
    ESP_LOGI(TAG, "Starting servo passthrough (bus %" PRIu32 " baud, console %" PRIu32 " baud)",
             baud_rate, console_baud);

    esp_err_t err = console::enter_passthrough(console_baud);
    if (err == ESP_OK) {
        err = servo::start_passthrough_forwarding(board::PC_UART_PORT);
        if (err != ESP_OK) {
            console::exit_passthrough();
        }
    }
    if (err != ESP_OK) {
        servo::release_bus();
    }
    return err;
}

static esp_err_t enter_snoop_locked(void)
{
    uint32_t baud_rate = 0;
    ESP_RETURN_ON_ERROR(servo::claim_bus(&baud_rate), TAG, "Cannot claim servo bus");
    ESP_LOGI(TAG, "Snooping on servo bus at %" PRIu32 " baud", baud_rate);
    const esp_err_t err = servo::start_snooping();
    if (err != ESP_OK) {
        servo::release_bus();
    }
    return err;
}

static esp_err_t enter_locked(Mode mode)
{
    switch (mode) {
    case Mode::Passthrough: return enter_passthrough_locked();
    case Mode::Snoop: return enter_snoop_locked();
    case Mode::Normal:
    default: return ESP_OK;
    }
}

/* With keep_claim the bus stays claimed for the next passthrough/snoop session;
 * releasing it would let the controller scan and poll in between. */
static esp_err_t leave_locked(Mode mode, bool keep_claim)
{
    if (mode == Mode::Normal) {
        return ESP_OK;
    }
    if (!mode_entered) {
        // Saved mode not restored yet: only the boot-time bus claim exists.
        if (!keep_claim) {
            ESP_RETURN_ON_ERROR(servo::release_bus(), TAG, "Cannot release servo bus");
        }
        mode_entered = true;
        return ESP_OK;
    }
    // Forwarding must stop before the console UART driver is released.
    ESP_RETURN_ON_ERROR(keep_claim ? servo::stop_bus_tasks() : servo::release_bus(), TAG,
                        "Cannot stop servo bus tasks");
    if (mode == Mode::Passthrough) {
        ESP_RETURN_ON_ERROR(console::exit_passthrough(), TAG, "Console restore failed");
    }
    ESP_LOGI(TAG, "Left %s mode", mode_name(mode));
    return ESP_OK;
}

static esp_err_t set_mode_locked(Mode mode)
{
    const Mode previous = current_mode;
    if (mode == previous) {
        return ESP_OK;
    }

    esp_err_t err = leave_locked(previous, mode != Mode::Normal);
    if (err != ESP_OK) {
        return err;
    }

    err = enter_locked(mode);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Entering %s mode failed: %s", mode_name(mode), esp_err_to_name(err));
        // The enter_* helpers release the bus on failure; fall back to normal.
        if (servo::is_bus_claimed()) {
            servo::release_bus();
        }
        apply_mode(Mode::Normal);
        return err;
    }
    apply_mode(mode);
    return ESP_OK;
}

static int bus_mode_command(int argc, char **argv)
{
    if (argc == 1) {
        printf("Bus mode: %s\n", mode_name(get_mode()));
        return 0;
    }
    Mode mode = Mode::Normal;
    if (argc != 2 || !parse_mode(argv[1], &mode)) {
        printf("Usage: bus_mode [normal|snoop]\n");
        return 1;
    }
    // Passthrough stops this console, which cannot be done from its own task.
    if (mode == Mode::Passthrough) {
        printf("Passthrough stops the console; select it from the web UI Mode page\n");
        return 1;
    }
    const esp_err_t err = set_mode(mode);
    if (err != ESP_OK) {
        printf("Failed to set bus mode: %s\n", esp_err_to_name(err));
        return 1;
    }
    printf("Bus mode: %s\n", mode_name(get_mode()));
    return 0;
}

static esp_err_t register_console_commands(void)
{
    constexpr esp_console_cmd_t cmd = {
        .command = "bus_mode",
        .help = "Show the servo bus mode, or switch between normal and snoop",
        .hint = "[normal|snoop]",
        .func = &bus_mode_command,
        .argtable = nullptr,
        .func_w_context = nullptr,
        .context = nullptr,
    };
    return esp_console_cmd_register(&cmd);
}

/* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    ESP_RETURN_ON_FALSE(!mutex, ESP_ERR_INVALID_STATE, TAG, "Bus mode already initialized");
    mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_NO_MEM, TAG, "Cannot create bus mode mutex");
    // Report the saved mode from the start; restore_saved_mode() enters it.
    const Mode saved = load_saved_mode();
    current_mode = saved;
    mode_entered = saved == Mode::Normal;
    update_indicators(saved);
    return console::add_commands(register_console_commands);
}

Mode saved_mode(void)
{
    return load_saved_mode();
}

esp_err_t restore_saved_mode(void)
{
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_INVALID_STATE, TAG, "Bus mode not initialized");
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    // Already entered if the mode was changed (web UI, button) during boot.
    if (!mode_entered) {
        const Mode saved = current_mode;
        ESP_LOGI(TAG, "Restoring %s mode saved before restart", mode_name(saved));
        err = enter_locked(saved);
        mode_entered = true;
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Entering %s mode failed: %s", mode_name(saved), esp_err_to_name(err));
            // Fall back to normal operation but keep the saved mode for the next boot.
            if (servo::is_bus_claimed()) {
                servo::release_bus();
            }
            current_mode = Mode::Normal;
            update_indicators(Mode::Normal);
        }
    }
    xSemaphoreGive(mutex);
    return err;
}

esp_err_t set_mode(Mode mode)
{
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_INVALID_STATE, TAG, "Bus mode not initialized");
    ESP_RETURN_ON_FALSE(is_valid_mode(static_cast<uint8_t>(mode)), ESP_ERR_INVALID_ARG, TAG,
                        "Invalid bus mode");
    xSemaphoreTake(mutex, portMAX_DELAY);
    const esp_err_t err = set_mode_locked(mode);
    xSemaphoreGive(mutex);
    return err;
}

Mode get_mode(void)
{
    return current_mode;
}

esp_err_t cycle_mode(void)
{
    ESP_RETURN_ON_FALSE(mutex, ESP_ERR_INVALID_STATE, TAG, "Bus mode not initialized");
    xSemaphoreTake(mutex, portMAX_DELAY);
    const Mode next = current_mode == Mode::Normal ? Mode::Passthrough
                    : current_mode == Mode::Passthrough ? Mode::Snoop
                    : Mode::Normal;
    const esp_err_t err = set_mode_locked(next);
    xSemaphoreGive(mutex);
    return err;
}

const char *mode_name(Mode mode)
{
    switch (mode) {
    case Mode::Passthrough: return "passthrough";
    case Mode::Snoop: return "snoop";
    case Mode::Normal:
    default: return "normal";
    }
}

bool parse_mode(const char *name, Mode *mode)
{
    for (Mode candidate : {Mode::Normal, Mode::Passthrough, Mode::Snoop}) {
        if (strcmp(name, mode_name(candidate)) == 0) {
            *mode = candidate;
            return true;
        }
    }
    return false;
}

uint32_t console_baud_rate(uint32_t servo_baud_rate)
{
    return std::min<uint32_t>(servo_baud_rate, CONFIG_PASSTHROUGH_MAX_CONSOLE_BAUD_RATE);
}

}
