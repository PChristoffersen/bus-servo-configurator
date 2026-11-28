#include "console.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <type_traits>
#include <freertos/FreeRTOS.h>
#include <esp_log.h>
#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_console.h>
#include <nvs.h>
#include <nvs_flash.h>


namespace console {

static constexpr char TAG[] = "console";

#define PROMPT_STR "configurator"
#define CONSOLE_MAX_COMMAND_LINE_LENGTH 256

static esp_console_repl_t *repl = nullptr;


 /* --------------------------------------------------------------------------------
 * Commands
 * -------------------------------------------------------------------------------- */

static int restart(int argc, char **argv)
{
    ESP_LOGI(TAG, "Restarting");
    esp_restart();
}

#if CONFIG_CONSOLE_DEBUG_COMMANDS

static void print_heap_caps(const char *prefix, uint32_t caps)
{
    size_t heap_total = heap_caps_get_total_size(caps);
    size_t heap_min = heap_caps_get_minimum_free_size(caps);
    size_t heap_free = heap_caps_get_free_size(caps);
    size_t heap_largest = heap_caps_get_largest_free_block(caps);

    printf("%-8s: %7u  %7u  %7u  %7u\n", prefix, heap_total, heap_free, heap_min, heap_largest);
}

static int heap_size(int argc, char **argv)
{
    printf("Heap Info:\n");

    printf("           Total    Free      Min    Largest\n");
    print_heap_caps("Default", MALLOC_CAP_DEFAULT);
    print_heap_caps("Internal", MALLOC_CAP_INTERNAL);
    printf("\n");

    return 0;
}

template<typename T>
static esp_err_t print_nvs_number(nvs_handle_t handle, const char *key,
                                  esp_err_t (*get_value)(nvs_handle_t, const char *, T *))
{
    T value;
    esp_err_t err = get_value(handle, key, &value);
    if (err == ESP_OK) {
        if constexpr (std::is_floating_point_v<T>) {
            printf("%.17g", static_cast<double>(value));
        } else if constexpr (std::is_signed_v<T>) {
            printf("%" PRIdMAX, static_cast<intmax_t>(value));
        } else {
            printf("%" PRIuMAX, static_cast<uintmax_t>(value));
        }
    }
    return err;
}

static esp_err_t print_nvs_value(nvs_handle_t handle, const nvs_entry_info_t &info)
{
    switch (info.type) {
        case NVS_TYPE_I8: return print_nvs_number(handle, info.key, nvs_get_i8);
        case NVS_TYPE_U8: return print_nvs_number(handle, info.key, nvs_get_u8);
        case NVS_TYPE_I16: return print_nvs_number(handle, info.key, nvs_get_i16);
        case NVS_TYPE_U16: return print_nvs_number(handle, info.key, nvs_get_u16);
        case NVS_TYPE_I32: return print_nvs_number(handle, info.key, nvs_get_i32);
        case NVS_TYPE_U32: return print_nvs_number(handle, info.key, nvs_get_u32);
        case NVS_TYPE_I64: return print_nvs_number(handle, info.key, nvs_get_i64);
        case NVS_TYPE_U64: return print_nvs_number(handle, info.key, nvs_get_u64);
        case NVS_TYPE_FLOAT: return print_nvs_number(handle, info.key, nvs_get_float);
        case NVS_TYPE_DOUBLE: return print_nvs_number(handle, info.key, nvs_get_double);
        case NVS_TYPE_BLOB: {
            size_t length = 0;
            esp_err_t err = nvs_get_blob(handle, info.key, nullptr, &length);
            if (err == ESP_OK) {
                printf("%zu bytes", length);
            }
            return err;
        }
        case NVS_TYPE_STR: {
            size_t length = 0;
            esp_err_t err = nvs_get_str(handle, info.key, nullptr, &length);
            if (err != ESP_OK) {
                return err;
            }
            auto *value = static_cast<char *>(malloc(length ? length : 1));
            if (!value) {
                return ESP_ERR_NO_MEM;
            }
            err = nvs_get_str(handle, info.key, value, &length);
            if (err == ESP_OK) {
                printf("\"%s\"", value);
            }
            free(value);
            return err;
        }
        default:
            return ESP_ERR_NOT_SUPPORTED;
    }
}

static const char *nvs_type_name(nvs_type_t type)
{
    switch (type) {
        case NVS_TYPE_I8: return "i8";
        case NVS_TYPE_U8: return "u8";
        case NVS_TYPE_I16: return "i16";
        case NVS_TYPE_U16: return "u16";
        case NVS_TYPE_I32: return "i32";
        case NVS_TYPE_U32: return "u32";
        case NVS_TYPE_I64: return "i64";
        case NVS_TYPE_U64: return "u64";
        case NVS_TYPE_FLOAT: return "float";
        case NVS_TYPE_DOUBLE: return "double";
        case NVS_TYPE_STR: return "string";
        case NVS_TYPE_BLOB: return "blob";
        default: return "unknown";
    }
}

static int nvs_list(int argc, char **argv)
{
    if (argc != 1) {
        printf("Usage: nvs_list\n");
        return 1;
    }

    nvs_iterator_t iterator = nullptr;
    esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, nullptr, NVS_TYPE_ANY, &iterator);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        printf("NVS partition is empty\n");
        return 0;
    }
    while (err == ESP_OK) {
        nvs_entry_info_t info;
        err = nvs_entry_info(iterator, &info);
        if (err != ESP_OK) {
            break;
        }

        nvs_handle_t handle;
        err = nvs_open(info.namespace_name, NVS_READONLY, &handle);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Cannot open namespace %s: %s", info.namespace_name, esp_err_to_name(err));
            break;
        }
        printf("%s/%s (%s): ", info.namespace_name, info.key, nvs_type_name(info.type));
        err = print_nvs_value(handle, info);
        nvs_close(handle);
        if (err != ESP_OK) {
            printf("<error: %s>\n", esp_err_to_name(err));
            break;
        }
        printf("\n");
        err = nvs_entry_next(&iterator);
    }
    nvs_release_iterator(iterator);
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Failed to list NVS: %s", esp_err_to_name(err));
        return 1;
    }
    return 0;
}

#endif

static int nvs_erase(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "confirm") != 0) {
        printf("Usage: nvs_erase confirm (erases the entire default NVS partition and restarts)\n");
        return 1;
    }
    esp_err_t err = nvs_flash_erase();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS erase failed: %s", esp_err_to_name(err));
    } else {
        printf("Default NVS partition erased\n");
    }
    printf("Restarting to reinitialize NVS\n");
    fflush(stdout);
    esp_restart();
}



#if CONFIG_CONSOLE_DEBUG_COMMANDS

static int task_cmp(const void *a_, const void *b_) 
{
    const TaskStatus_t *a = static_cast<const TaskStatus_t*>(a_);
    const TaskStatus_t *b = static_cast<const TaskStatus_t*>(b_);
    if (a->uxCurrentPriority==b->uxCurrentPriority) {
        return strcmp(a->pcTaskName, b->pcTaskName);
    }
    return a->uxCurrentPriority>b->uxCurrentPriority ? -1 : 1;
}

static int tasks_info(int argc, char **argv)
{
    TaskStatus_t *status = nullptr;
    UBaseType_t status_size;
    UBaseType_t status_count;
    uint32_t total_runtime = 0;

    status_size = uxTaskGetNumberOfTasks() + 5;
    status = static_cast<TaskStatus_t*>(calloc(status_size, sizeof(TaskStatus_t)));

    status_count = uxTaskGetSystemState(status, status_size, &total_runtime);

    qsort(status, status_count, sizeof(TaskStatus_t), task_cmp);


    printf("Name           State  Pri  Core   Stack               CPU\n");
    printf("---------------------------------------------------------\n");
    
    total_runtime /= 100;
    for (uint i=0; i<status_count; i++) {
        TaskStatus_t *st = &status[i];
        char state = ' ';
        uint32_t percentage = st->ulRunTimeCounter / total_runtime;

        switch (st->eCurrentState) {
            case eRunning:     /* A task is querying the state of itself, so must be running. */
                state = 'X';
                break;
            case eReady:       /* The task being queried is in a ready or pending ready list. */
                state = 'R';
                break;
            case eBlocked:     /* The task being queried is in the Blocked state. */
                state = 'B';
                break;
            case eSuspended:   /* The task being queried is in the Suspended state, or is in the Blocked state with an infi
nite time out. */
                state = 'S';
                break;
            case eDeleted:     /* The task being queried has been deleted, but its TCB has not yet been freed. */
                state = 'D';
                break;
            case eInvalid:     /* Used as an 'invalid state' value. */
                state = '!';
                break;
        }

        printf("%-16s %c     %2u     %c %7lu %12lu %3lu%%\n",
            st->pcTaskName, 
            state,
            st->uxCurrentPriority,
            #if ( configTASKLIST_INCLUDE_COREID == 1 )
            st->xCoreID==tskNO_AFFINITY ? '-' : ('0'+st->xCoreID),
            #else
            '?',
            #endif
            st->usStackHighWaterMark,
            st->ulRunTimeCounter,
            percentage
            );
    }

    free(status);
    return 0;
}

#endif


static esp_err_t register_commands(void)
{
    {
        constexpr esp_console_cmd_t cmd = {
            .command = "restart",
            .help = "Software reset of the chip",
            .hint = nullptr,
            .func = &restart,
            .argtable = nullptr,
            .func_w_context = nullptr,
            .context = nullptr,
        };
        ESP_RETURN_ON_ERROR(esp_console_cmd_register(&cmd), TAG, "Failed to register restart command");
    }
    #if CONFIG_CONSOLE_DEBUG_COMMANDS
    {
        constexpr esp_console_cmd_t heap_cmd = {
            .command = "heap",
            .help = "Get heap information",
            .hint = nullptr,
            .func = &heap_size,
            .argtable = nullptr,
            .func_w_context = nullptr,
            .context = nullptr,
        };
        ESP_RETURN_ON_ERROR(esp_console_cmd_register(&heap_cmd), TAG, "Failed to register heap command");

    }
    {
        constexpr esp_console_cmd_t cmd = {
            .command = "nvs_list",
            .help = "List NVS values and blob sizes (may expose secrets)",
            .hint = nullptr,
            .func = &nvs_list,
            .argtable = nullptr,
            .func_w_context = nullptr,
            .context = nullptr,
        };
        ESP_RETURN_ON_ERROR(esp_console_cmd_register(&cmd), TAG, "Failed to register nvs_list command");
    }
    #endif
    {
        constexpr esp_console_cmd_t cmd = {
            .command = "nvs_erase",
            .help = "Erase the default NVS partition and restart; requires 'confirm'",
            .hint = nullptr,
            .func = &nvs_erase,
            .argtable = nullptr,
            .func_w_context = nullptr,
            .context = nullptr,
        };
        ESP_RETURN_ON_ERROR(esp_console_cmd_register(&cmd), TAG, "Failed to register nvs_erase command");
    }
    #if CONFIG_CONSOLE_DEBUG_COMMANDS
    {
        const esp_console_cmd_t cmd = {
            .command = "tasks",
            .help = "Get information about running tasks",
            .hint = nullptr,
            .func = &tasks_info,
            .argtable = nullptr,
            .func_w_context = nullptr,
            .context = nullptr,
        };
        ESP_RETURN_ON_ERROR(esp_console_cmd_register(&cmd), TAG, "Failed to register tasks command");
    }
    #endif

    return ESP_OK;
}

 /* --------------------------------------------------------------------------------
 * Public
 * -------------------------------------------------------------------------------- */

esp_err_t init(void)
{
    ESP_LOGI(TAG, "Console init");
    
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = PROMPT_STR ">";
    repl_config.max_cmdline_length = CONSOLE_MAX_COMMAND_LINE_LENGTH;
    repl_config.task_stack_size = 6*1024;

    ESP_RETURN_ON_ERROR(esp_console_register_help_command(), TAG, "Failed to register console help command");
    ESP_RETURN_ON_ERROR(register_commands(), TAG, "Console command registration failed");

    esp_console_dev_uart_config_t hw_config = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    return esp_console_new_repl_uart(&hw_config, &repl_config, &repl);
}


esp_err_t start(void)
{
    return esp_console_start_repl(repl);
}


esp_err_t stop(void)
{
    return esp_console_stop_repl(repl);
}

}