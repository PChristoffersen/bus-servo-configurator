#pragma once

/*
 * Register map and protocol helpers for SMS/STS series servos that complement
 * the vendored FTServo_Arduino SMS_STS class without modifying it.
 */

#include "SMS_STS.h"

//-------EPROM(read only)--------
#define SMS_STS_FIRMWARE_MAJOR 0
#define SMS_STS_FIRMWARE_MINOR 1

//-------EPROM(read/write)--------
#define SMS_STS_MAX_TORQUE_L 16
#define SMS_STS_MAX_TORQUE_H 17
#define SMS_STS_P_COEF 21
#define SMS_STS_D_COEF 22
#define SMS_STS_I_COEF 23

//-------SRAM(read only)--------
// Error flags, the same bits as the error byte of every reply
#define SMS_STS_SERVO_STATUS 65
#define SMS_STS_STATUS_VOLTAGE (1 << 0)
#define SMS_STS_STATUS_SENSOR (1 << 1)
#define SMS_STS_STATUS_TEMPERATURE (1 << 2)
#define SMS_STS_STATUS_CURRENT (1 << 3)
#define SMS_STS_STATUS_ANGLE (1 << 4)
#define SMS_STS_STATUS_OVERLOAD (1 << 5)

// Sign bit of sign-magnitude encoded feedback registers
#define SMS_STS_POSITION_SIGN_BIT 15
#define SMS_STS_SPEED_SIGN_BIT 15
#define SMS_STS_LOAD_SIGN_BIT 10
#define SMS_STS_CURRENT_SIGN_BIT 15

// Contiguous RAM status block from torque enable through present current
#define SMS_STS_STATUS_START SMS_STS_TORQUE_ENABLE
#define SMS_STS_STATUS_LEN (SMS_STS_PRESENT_CURRENT_H - SMS_STS_STATUS_START + 1)

// Number of readable EEPROM registers (addresses 0-1 and 3-36)
#define SMS_STS_EPROM_REGISTER_COUNT 36

// Number of codes for the SMS_STS_BAUD_RATE register
#define SMS_STS_BAUD_RATE_CODE_COUNT 8

// Per-servo framing overhead of a sync read response packet
#define SMS_STS_SYNC_READ_PACKET_OVERHEAD 6

class SMS_STS_Ex : public SMS_STS
{
public:
	SMS_STS_Ex();
	SMS_STS_Ex(u8 End);
	SMS_STS_Ex(u8 End, u8 Level);

	// Bit rate of each SMS_STS_BAUD_RATE register code
	static constexpr u32 BaudRateCodes[SMS_STS_BAUD_RATE_CODE_COUNT] = {
		1000000, 500000, 250000, 128000, 115200, 76800, 57600, 38400
	};

	static constexpr u32 syncReadResponseSize(u32 IDN, u32 nLen)
	{
		return IDN * (nLen + SMS_STS_SYNC_READ_PACKET_OVERHEAD);
	}

	// Wire time for a sync read response at 8N1 plus per-servo and fixed slack
	static u32 syncReadTimeOut(u8 IDN, u8 nLen, u32 BaudRate);

	/*
	 * Sync read with the receive length and timeout sized for the request. The
	 * buffer from syncReadBegin() must fit IDN servos of nLen bytes.
	 * Returns the number of bytes received.
	 */
	using SCS::syncReadPacketTx;
	int syncReadPacketTx(u8 ID[], u8 IDN, u8 MemAddr, u8 nLen, u32 BaudRate);

	// Decode a sign-magnitude register word
	int decodeSignedWord(const u8 *nDat, u8 SignBit);

	/*
	 * Read all EEPROM registers. Addr[i] / nDat[i] receive the address and value
	 * of each register in address order. Returns SMS_STS_EPROM_REGISTER_COUNT on
	 * success and 0 on failure.
	 */
	int ReadEprom(u8 ID, u8 Addr[SMS_STS_EPROM_REGISTER_COUNT], u8 nDat[SMS_STS_EPROM_REGISTER_COUNT]);

	/*
	 * Unlock the EEPROM, retrying once and verifying the lock register when the
	 * servo does not acknowledge the write. Returns 1 when unlocked is confirmed.
	 */
	int UnlockEpromVerified(u8 ID);

	/*
	 * Lock the EEPROM, retrying once and falling back to reading the lock
	 * register back when the servo does not acknowledge the write. Returns 1
	 * when the lock is acknowledged or confirmed by readback, 0 otherwise.
	 */
	int LockEpromVerified(u8 ID);

	/*
	 * Poll the servo with ping until it answers or TimeOutMs elapses. The servo
	 * stops responding while it commits EEPROM writes to flash. Returns 1 when
	 * the servo responded.
	 */
	int waitResponsive(u8 ID, u32 TimeOutMs = EPROM_BUSY_TIMEOUT_MS);

	/*
	 * Write an EEPROM byte / word. When the write is not acknowledged, wait for
	 * the servo to finish its flash commit, verify by readback and retry the
	 * write if needed. Returns 1 when acknowledged or confirmed by readback.
	 */
	int writeByteVerified(u8 ID, u8 MemAddr, u8 bDat);
	int writeWordVerified(u8 ID, u8 MemAddr, u16 wDat);

	static constexpr u32 EPROM_BUSY_TIMEOUT_MS = 500;

private:
	int lockConfirmed(u8 ID, int *ReadResult, u8 *LockValue);
	int writeVerified(u8 ID, u8 MemAddr, u8 *nDat, u8 nLen);
};
