#pragma once

#include <cstddef>
#include <cstdint>

#include <esp_err.h>

#include <feetech_sts_decoder.h>

/*
 * Ring buffer of decoded bus traffic seen in passthrough and snoop mode. Written
 * by the telemetry task only; read by the web server.
 */
namespace packet_log {

enum class Kind : uint8_t {
    Request = 0,
    Reply = 1,
    BadChecksum = 2,  // value = checksum as received
    MissingReply = 3, // id = servo that did not answer, code = request instruction
    Noise = 4,        // value = bytes outside packet frames
    Dropped = 5,      // value = packets lost because the sniff queue was full
};

enum class Source : uint8_t {
    Host = 0,  // Passthrough: from the PC
    Servo = 1, // Passthrough: from the servo bus
    Bus = 2,   // Snoop: requests and replies share the line
};

esp_err_t init(void);

/* Drop all entries; sequence numbers keep counting. */
void clear(void);

/* value: see Kind (0 for requests and replies). */
void add(Kind kind, Source source, uint64_t at_us, uint8_t id, uint8_t code, uint16_t value,
         const fsts_packet_t *packet);

/*
 * Copy entries with a sequence number after since_seq into buffer, as many as
 * fit. Format (little-endian):
 *   header: u8 'L', u8 version 1, u32 first available seq, u32 last seq, u32 uptime ms
 *   entries: u32 seq, u8 kind, u8 source, u32 time ms, u16 microseconds within the ms,
 *            u16 value, u8 id, u8 code, u8 param count, u8 flags (bit 0 truncated),
 *            u8 params[param count]
 * Returns the number of bytes written.
 */
size_t read(uint32_t since_seq, uint8_t *buffer, size_t capacity);

} // namespace packet_log
