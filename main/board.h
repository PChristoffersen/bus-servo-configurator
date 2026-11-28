#pragma once

#include <esp_err.h>
#include <stdint.h>
#include <soc/gpio_num.h>
#include <hal/spi_types.h>
#include <hal/uart_types.h>
#include <driver/i2c_master.h>

namespace board {

constexpr gpio_num_t RGB_LED_PIN    { GPIO_NUM_23 };
constexpr size_t RGB_LED_COUNT      { 2 };

constexpr gpio_num_t I2C_SDA_PIN    { GPIO_NUM_21 };
constexpr gpio_num_t I2C_SCL_PIN    { GPIO_NUM_22 };
constexpr i2c_port_t I2C_PORT       { I2C_NUM_0 };

constexpr gpio_num_t SERVO_RX_PIN   { GPIO_NUM_18 };
constexpr gpio_num_t SERVO_TX_PIN   { GPIO_NUM_19 };
constexpr uart_port_t SERVO_UART_PORT { UART_NUM_1 };

constexpr uart_port_t PC_UART_PORT { static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM) };

constexpr gpio_num_t BUTTON_PIN     { GPIO_NUM_0 };


esp_err_t init(void);

}
