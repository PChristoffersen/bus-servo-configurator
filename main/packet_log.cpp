#include "packet_log.h"

#include <algorithm>
#include <cstring>

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "sdkconfig.h"

namespace packet_log {
namespace {

constexpr size_t CAPACITY = CONFIG_PACKET_LOG_BUFFER_KB * 1024;
constexpr size_t ENTRY_HEADER_SIZE = 18;
constexpr size_t READ_HEADER_SIZE = 14;
constexpr uint8_t FLAG_TRUNCATED = 0x01;

/* Each record is stored as u8 length followed by the entry bytes, wrapping at the end. */
uint8_t ring[CAPACITY];
size_t tail = 0;  // Oldest record
size_t used = 0;
uint32_t first_seq = 1;
uint32_t next_seq = 1;
SemaphoreHandle_t mutex = nullptr;

void put_u16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
void put_u32(uint8_t *p, uint32_t v) { put_u16(p, v); put_u16(p + 2, v >> 16); }

uint8_t ring_at(size_t offset) { return ring[(tail + offset) % CAPACITY]; }

void ring_copy_out(size_t position, uint8_t *out, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        out[i] = ring[(position + i) % CAPACITY];
    }
}

void drop_oldest(void)
{
    const size_t length = 1 + ring_at(0);
    tail = (tail + length) % CAPACITY;
    used -= length;
    first_seq++;
}

} // namespace

esp_err_t init(void)
{
    mutex = xSemaphoreCreateMutex();
    return mutex ? ESP_OK : ESP_ERR_NO_MEM;
}

void clear(void)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    tail = 0;
    used = 0;
    first_seq = next_seq;
    xSemaphoreGive(mutex);
}

void add(Kind kind, Source source, uint64_t at_us, uint8_t id, uint8_t code, uint16_t value,
         const fsts_packet_t *packet)
{
    uint8_t entry[ENTRY_HEADER_SIZE + FSTS_PACKET_MAX_PARAMS];
    const uint8_t count = packet ? packet->param_count : 0;
    entry[4] = static_cast<uint8_t>(kind);
    entry[5] = static_cast<uint8_t>(source);
    put_u32(entry + 6, static_cast<uint32_t>(at_us / 1000));
    put_u16(entry + 10, static_cast<uint16_t>(at_us % 1000));
    put_u16(entry + 12, value);
    entry[14] = id;
    entry[15] = code;
    entry[16] = count;
    entry[17] = packet && packet->truncated ? FLAG_TRUNCATED : 0;
    if (count > 0) {
        memcpy(entry + ENTRY_HEADER_SIZE, packet->params, count);
    }
    const size_t length = ENTRY_HEADER_SIZE + count;

    xSemaphoreTake(mutex, portMAX_DELAY);
    put_u32(entry, next_seq++);
    while (CAPACITY - used < length + 1) {
        drop_oldest();
    }
    size_t position = (tail + used) % CAPACITY;
    ring[position] = static_cast<uint8_t>(length);
    for (size_t i = 0; i < length; i++) {
        ring[(position + 1 + i) % CAPACITY] = entry[i];
    }
    used += length + 1;
    xSemaphoreGive(mutex);
}

size_t read(uint32_t since_seq, uint8_t *buffer, size_t capacity)
{
    if (capacity < READ_HEADER_SIZE) {
        return 0;
    }
    xSemaphoreTake(mutex, portMAX_DELAY);
    buffer[0] = 'L';
    buffer[1] = 1;
    put_u32(buffer + 2, first_seq);
    put_u32(buffer + 6, next_seq - 1);
    put_u32(buffer + 10, static_cast<uint32_t>(esp_timer_get_time() / 1000));
    size_t written = READ_HEADER_SIZE;

    size_t offset = 0;
    uint32_t seq = first_seq;
    while (offset < used) {
        const size_t length = ring_at(offset);
        if (seq > since_seq) {
            if (written + length > capacity) {
                break;
            }
            ring_copy_out((tail + offset + 1) % CAPACITY, buffer + written, length);
            written += length;
        }
        offset += 1 + length;
        seq++;
    }
    xSemaphoreGive(mutex);
    return written;
}

} // namespace packet_log
