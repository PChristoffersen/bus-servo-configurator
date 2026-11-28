#include "SMS_STS_Ex.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char *TAG = "SMS_STS_Ex";

struct EpromBlock {
	u8 Addr;
	u8 Len;
};

// Readable EEPROM register blocks (address 2 is reserved)
static constexpr EpromBlock EPROM_BLOCKS[] = {
	{SMS_STS_FIRMWARE_MAJOR, 2},
	{SMS_STS_MODEL_L, 6},
	{SMS_STS_MIN_ANGLE_LIMIT_L, 17},
	{SMS_STS_CW_DEAD, 5},
	{SMS_STS_OFS_L, 6},
};

static constexpr int eepromBlocksLength()
{
	int len = 0;
	for (const EpromBlock &block : EPROM_BLOCKS) {
		len += block.Len;
	}
	return len;
}

static_assert(eepromBlocksLength() == SMS_STS_EPROM_REGISTER_COUNT);

SMS_STS_Ex::SMS_STS_Ex()
{
}

SMS_STS_Ex::SMS_STS_Ex(u8 End)
	: SMS_STS(End)
{
}

SMS_STS_Ex::SMS_STS_Ex(u8 End, u8 Level)
	: SMS_STS(End, Level)
{
}

u32 SMS_STS_Ex::syncReadTimeOut(u8 IDN, u8 nLen, u32 BaudRate)
{
	const uint64_t responseBytes = syncReadResponseSize(IDN, nLen);
	const uint64_t wireTimeMs = (responseBytes * 10 * 1000 + BaudRate - 1) / BaudRate;
	return static_cast<u32>(wireTimeMs + IDN + 5);
}

int SMS_STS_Ex::syncReadPacketTx(u8 ID[], u8 IDN, u8 MemAddr, u8 nLen, u32 BaudRate)
{
	syncReadRxBuffMax = static_cast<u16>(syncReadResponseSize(IDN, nLen));
	syncTimeOut = syncReadTimeOut(IDN, nLen, BaudRate);
	return SCS::syncReadPacketTx(ID, IDN, MemAddr, nLen);
}

int SMS_STS_Ex::decodeSignedWord(const u8 *nDat, u8 SignBit)
{
	const u16 value = SCS2Host(nDat[0], nDat[1]);
	const u16 signMask = static_cast<u16>(1U << SignBit);
	if (value & signMask) {
		return -static_cast<int>(value & static_cast<u16>(~signMask));
	}
	return value;
}

int SMS_STS_Ex::ReadEprom(u8 ID, u8 Addr[SMS_STS_EPROM_REGISTER_COUNT], u8 nDat[SMS_STS_EPROM_REGISTER_COUNT])
{
	int index = 0;
	for (const EpromBlock &block : EPROM_BLOCKS) {
		if (Read(ID, block.Addr, &nDat[index], block.Len) != block.Len) {
			return 0;
		}
		for (u8 i = 0; i < block.Len; i++) {
			Addr[index++] = static_cast<u8>(block.Addr + i);
		}
	}
	return index;
}

int SMS_STS_Ex::lockConfirmed(u8 ID, int *ReadResult, u8 *LockValue)
{
	*LockValue = 0;
	*ReadResult = Read(ID, SMS_STS_LOCK, LockValue, 1);
	return *ReadResult == 1 && *LockValue == 1;
}

int SMS_STS_Ex::UnlockEpromVerified(u8 ID)
{
	if (unLockEprom(ID) == 1) {
		return 1;
	}

	waitResponsive(ID);
	u8 lockValue = 1;
	int lockRead = Read(ID, SMS_STS_LOCK, &lockValue, 1);
	if (lockRead == 1 && lockValue == 0) {
		ESP_LOGW(TAG, "EEPROM unlock ACK missing for servo %u; readback confirms unlocked", ID);
		return 1;
	}

	if (unLockEprom(ID) == 1) {
		ESP_LOGW(TAG, "EEPROM unlock retry acknowledged for servo %u", ID);
		return 1;
	}

	waitResponsive(ID);
	lockValue = 1;
	lockRead = Read(ID, SMS_STS_LOCK, &lockValue, 1);
	if (lockRead == 1 && lockValue == 0) {
		ESP_LOGW(TAG, "EEPROM unlock ACK missing after retry for servo %u; readback confirms unlocked", ID);
		return 1;
	}

	ESP_LOGE(TAG, "Failed to confirm EEPROM unlock for servo %u (read=%d, value=%u)",
		ID, lockRead, lockValue);
	return 0;
}

int SMS_STS_Ex::LockEpromVerified(u8 ID)
{
	if (LockEprom(ID) == 1) {
		return 1;
	}

	int lockRead = 0;
	u8 lockValue = 0;
	waitResponsive(ID);
	if (lockConfirmed(ID, &lockRead, &lockValue)) {
		ESP_LOGW(TAG, "EEPROM lock ACK missing for servo %u; readback confirms locked", ID);
		return 1;
	}

	if (LockEprom(ID) == 1) {
		ESP_LOGW(TAG, "EEPROM lock retry acknowledged for servo %u", ID);
		return 1;
	}

	waitResponsive(ID);
	if (lockConfirmed(ID, &lockRead, &lockValue)) {
		ESP_LOGW(TAG, "EEPROM lock ACK missing after retry for servo %u; readback confirms locked", ID);
		return 1;
	}

	ESP_LOGE(TAG, "Failed to confirm EEPROM lock for servo %u (read=%d, value=%u)",
		ID, lockRead, lockValue);
	return 0;
}

int SMS_STS_Ex::waitResponsive(u8 ID, u32 TimeOutMs)
{
	const TickType_t start = xTaskGetTickCount();
	const TickType_t timeout = pdMS_TO_TICKS(TimeOutMs);
	const TickType_t pollDelay = pdMS_TO_TICKS(5) > 0 ? pdMS_TO_TICKS(5) : 1;
	while (true) {
		if (Ping(ID) == ID) {
			return 1;
		}
		if (xTaskGetTickCount() - start >= timeout) {
			return 0;
		}
		vTaskDelay(pollDelay);
	}
}

int SMS_STS_Ex::writeVerified(u8 ID, u8 MemAddr, u8 *nDat, u8 nLen)
{
	constexpr int MAX_ATTEMPTS = 3;
	u8 readback[2] = {};
	int readResult = 0;
	for (int attempt = 0; attempt < MAX_ATTEMPTS; attempt++) {
		if (genWrite(ID, MemAddr, nDat, nLen) == 1) {
			if (attempt > 0) {
				ESP_LOGW(TAG, "EEPROM write retry acknowledged for servo %u at address %u",
					ID, MemAddr);
			}
			return 1;
		}
		if (!waitResponsive(ID)) {
			continue;
		}
		readResult = Read(ID, MemAddr, readback, nLen);
		if (readResult == nLen && readback[0] == nDat[0] && (nLen < 2 || readback[1] == nDat[1])) {
			ESP_LOGW(TAG, "EEPROM write ACK missing for servo %u at address %u; readback confirms value",
				ID, MemAddr);
			return 1;
		}
	}
	ESP_LOGE(TAG, "EEPROM write failed for servo %u at address %u (read=%d, error=%u)",
		ID, MemAddr, readResult, getLastError());
	return 0;
}

int SMS_STS_Ex::writeByteVerified(u8 ID, u8 MemAddr, u8 bDat)
{
	return writeVerified(ID, MemAddr, &bDat, 1);
}

int SMS_STS_Ex::writeWordVerified(u8 ID, u8 MemAddr, u16 wDat)
{
	u8 bBuf[2];
	Host2SCS(bBuf + 0, bBuf + 1, wDat);
	return writeVerified(ID, MemAddr, bBuf, 2);
}
