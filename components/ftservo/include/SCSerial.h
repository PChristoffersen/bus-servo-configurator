#pragma once

/*
 * ESP-IDF replacement for the Arduino SCSerial hardware interface layer of
 * FTServo_Arduino. The upstream protocol classes (SCSCL, SMS_STS, HLSCL)
 * include "SCSerial.h" and derive from SCSerial, so this header must keep the
 * same class name and constructors.
 */

#include <driver/uart.h>
#include <freertos/FreeRTOS.h>
#include <stdint.h>

#include "SCS.h"

class SCSerial : public SCS
{
public:
	SCSerial();
	SCSerial(u8 End);
	SCSerial(u8 End, u8 Level);

	/*
	 * Attach to a UART port. If the UART driver is not installed yet it is
	 * installed and configured (8N1, no flow control) using the given baud rate
	 * and pins. Pass UART_PIN_NO_CHANGE to leave a pin unchanged.
	 */
	esp_err_t begin(uart_port_t port, int baudRate, int txPin, int rxPin);

	/* Attach to a UART port whose driver has already been installed and configured. */
	void attach(uart_port_t port);
	uint64_t getRxByteCount() const { return rxByteCount; }
	uint64_t getTxByteCount() const { return txByteCount; }

protected:
	int writeSCS(unsigned char *nDat, int nLen) override;
	int readSCS(unsigned char *nDat, int nLen) override;
	int readSCS(unsigned char *nDat, int nLen, unsigned long TimeOut) override;
	int writeSCS(unsigned char bDat) override;
	void rFlushSCS() override;
	void wFlushSCS() override;

public:
	unsigned long IOTimeOut; // Inter-byte read timeout in milliseconds
	uart_port_t uartPort;

private:
	uint64_t rxByteCount = 0;
	uint64_t txByteCount = 0;
};
