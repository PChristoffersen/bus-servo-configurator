#include "SCSerial.h"

#include <stddef.h>
#include <esp_log.h>

static const char *TAG = "SCSerial";

static constexpr int UART_RX_BUFFER_SIZE = 256;
static constexpr int UART_TX_BUFFER_SIZE = 256;
static constexpr unsigned long DEFAULT_IO_TIMEOUT_MS = 10;
static constexpr unsigned long TX_DONE_TIMEOUT_MS = 100;

SCSerial::SCSerial()
	: IOTimeOut(DEFAULT_IO_TIMEOUT_MS), uartPort(UART_NUM_MAX)
{
}

SCSerial::SCSerial(u8 End)
	: SCS(End), IOTimeOut(DEFAULT_IO_TIMEOUT_MS), uartPort(UART_NUM_MAX)
{
}

SCSerial::SCSerial(u8 End, u8 Level)
	: SCS(End, Level), IOTimeOut(DEFAULT_IO_TIMEOUT_MS), uartPort(UART_NUM_MAX)
{
}

esp_err_t SCSerial::begin(uart_port_t port, int baudRate, int txPin, int rxPin)
{
	if (!uart_is_driver_installed(port)) {
		esp_err_t err = uart_driver_install(port, UART_RX_BUFFER_SIZE, UART_TX_BUFFER_SIZE, 0, nullptr, 0);
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "uart_driver_install failed: %s", esp_err_to_name(err));
			return err;
		}
	}

	uart_config_t config = {};
	config.baud_rate = baudRate;
	config.data_bits = UART_DATA_8_BITS;
	config.parity = UART_PARITY_DISABLE;
	config.stop_bits = UART_STOP_BITS_1;
	config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
	config.source_clk = UART_SCLK_DEFAULT;

	esp_err_t err = uart_param_config(port, &config);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "uart_param_config failed: %s", esp_err_to_name(err));
		return err;
	}

	err = uart_set_pin(port, txPin, rxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "uart_set_pin failed: %s", esp_err_to_name(err));
		return err;
	}

	uartPort = port;
	return ESP_OK;
}

void SCSerial::attach(uart_port_t port)
{
	uartPort = port;
}

int SCSerial::readSCS(unsigned char *nDat, int nLen, unsigned long TimeOut)
{
	if (uartPort >= UART_NUM_MAX || nLen <= 0) {
		return 0;
	}

	// Total timeout for the whole read
	int size = 0;
	TickType_t start = xTaskGetTickCount();
	TickType_t timeout = pdMS_TO_TICKS(TimeOut);
	while (size < nLen) {
		TickType_t elapsed = xTaskGetTickCount() - start;
		if (elapsed > timeout) {
			break;
		}
		unsigned char discard;
		unsigned char *dst = nDat ? nDat + size : &discard;
		int toRead = nDat ? nLen - size : 1;
		int n = uart_read_bytes(uartPort, dst, toRead, timeout - elapsed + 1);
		if (n <= 0) {
			break;
		}
		size += n;
		rxByteCount += static_cast<uint64_t>(n);
	}
	return size;
}

int SCSerial::readSCS(unsigned char *nDat, int nLen)
{
	if (uartPort >= UART_NUM_MAX || nLen <= 0) {
		return 0;
	}

	// Timeout restarts whenever data is received (inter-byte timeout)
	int size = 0;
	TickType_t timeout = pdMS_TO_TICKS(IOTimeOut) + 1;
	while (size < nLen) {
		unsigned char discard;
		unsigned char *dst = nDat ? nDat + size : &discard;
		int toRead = nDat ? nLen - size : 1;
		int n = uart_read_bytes(uartPort, dst, toRead, timeout);
		if (n <= 0) {
			break;
		}
		size += n;
		rxByteCount += static_cast<uint64_t>(n);
	}
	return size;
}

int SCSerial::writeSCS(unsigned char *nDat, int nLen)
{
	if (nDat == nullptr || uartPort >= UART_NUM_MAX) {
		return 0;
	}
	const int written = uart_write_bytes(uartPort, nDat, nLen);
	if (written > 0) {
		txByteCount += static_cast<uint64_t>(written);
	}
	return written;
}

int SCSerial::writeSCS(unsigned char bDat)
{
	if (uartPort >= UART_NUM_MAX) {
		return 0;
	}
	const int written = uart_write_bytes(uartPort, &bDat, 1);
	if (written > 0) {
		txByteCount += static_cast<uint64_t>(written);
	}
	return written;
}

void SCSerial::rFlushSCS()
{
	if (uartPort < UART_NUM_MAX) {
		size_t buffered_bytes = 0;
		if (uart_get_buffered_data_len(uartPort, &buffered_bytes) == ESP_OK) {
			rxByteCount += buffered_bytes;
		}
		uart_flush_input(uartPort);
	}
}

void SCSerial::wFlushSCS()
{
	if (uartPort < UART_NUM_MAX) {
		// Ensure the packet is on the wire before read timeouts start counting
		uart_wait_tx_done(uartPort, pdMS_TO_TICKS(TX_DONE_TIMEOUT_MS));
	}
}
