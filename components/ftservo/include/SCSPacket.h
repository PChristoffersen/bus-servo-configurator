#pragma once

/*
 * Passive decoding of Feetech SCS/STS bus traffic. These helpers do not touch
 * the bus; they interpret bytes observed elsewhere, e.g. while forwarding
 * traffic between a PC and the servos.
 */

#include <stddef.h>
#include <stdint.h>

#include "INST.h"

// Packet framing: FF FF ID LEN CODE PARAMS... CHECKSUM
struct SCSPacket
{
	static constexpr size_t MAX_PARAMS = 48;

	u8 ID;
	u8 Code;		 // Instruction for requests, error status for replies
	u8 ParamCount;	 // Number of bytes stored in Params
	bool Truncated;	 // More than MAX_PARAMS parameters; Params holds the first ones
	u8 Params[MAX_PARAMS];
	u8 Checksum;	 // As received; wrong when decode() reports BadChecksum
};

enum class SCSDecodeResult : u8
{
	None,		  // Byte consumed, no packet completed
	Packet,		  // Valid packet
	BadChecksum,  // Complete frame whose checksum did not match
};

class SCSPacketDecoder
{
public:
	/*
	 * Feed one byte of a single-direction stream. Returns true and fills Packet
	 * when a packet with a valid checksum completes. Invalid packets are dropped
	 * and the decoder resynchronises on the next header.
	 */
	bool feed(u8 Byte, SCSPacket *Packet);
	/*
	 * Like feed(), but also reports frames with a wrong checksum (Packet is
	 * filled with what was received).
	 */
	SCSDecodeResult decode(u8 Byte, SCSPacket *Packet);
	/* Bytes discarded outside packet frames since the last call. */
	u32 takeSkippedBytes();

	using Sink = void (*)(void *Context, SCSDecodeResult Result, const SCSPacket &Packet);
	/*
	 * Stream decoding with resynchronisation. Like decode(), but after a bad
	 * checksum the bytes following that frame's header are scanned again, so
	 * packets swallowed by a corrupted length byte are still reported. Every
	 * completed packet (valid or bad checksum) is passed to Emit.
	 */
	void push(u8 Byte, Sink Emit, void *Context);
	/*
	 * The line went idle: a frame cannot continue across a gap, so an
	 * unfinished frame is dropped and its bytes after the header are scanned
	 * again for packets that started inside it.
	 */
	void abandon(Sink Emit, void *Context);
	bool inFrame() const { return state != State::Header1; }
	void reset();

private:
	enum class State : u8 { Header1, Header2, Id, Length, Data };

	// Re-decode Count bytes; CountSkipped controls whether unmatched bytes count as noise.
	void replay(const u8 *Bytes, size_t Count, bool CountSkipped, Sink Emit, void *Context);
	size_t frameBytesAfterHeader(u8 *Out) const;

	State state = State::Header1;
	u8 id = 0;
	u8 length = 0;
	u8 index = 0;
	u32 skipped = 0;
	bool countSkipped = true;  // Off while replaying bytes of an already reported bad frame
	u8 data[UINT8_MAX];
};

// Result of a servo reply matched against the request it answers
struct SCSReplyMatch
{
	u8 ID;
	bool HasRegisters;		 // Data holds Length register values starting at Address
	u8 Address;
	u8 Length;
	const u8 *Data;			 // Points into the reply packet passed to onReply()
};

/*
 * Pairs requests with the replies that follow them on the half-duplex bus.
 * Feed both directions in arrival order. PING, READ and SYNC_READ requests are
 * tracked; any other request clears the pending one.
 */
class SCSReplyMatcher
{
public:
	static constexpr uint32_t REPLY_TIMEOUT_MS = 100;
	static constexpr uint32_t RETRY_MIN_GAP_MS = 2;

	void onRequest(const SCSPacket &Request, uint32_t TimeMs);
	/*
	 * Returns false when the reply cannot be used (truncated). Otherwise fills
	 * Match; HasRegisters is set only when the reply answers a pending READ or
	 * SYNC_READ with the requested length.
	 */
	bool onReply(const SCSPacket &Reply, uint32_t TimeMs, SCSReplyMatch *Match);
	/*
	 * For a stream where requests and replies share one line (e.g. listening on
	 * the bus): true when Packet looks like the reply to the pending request,
	 * i.e. it arrives within WindowMs, comes from an addressed servo and has the
	 * expected parameter count. A copy of the pending request arriving at least
	 * RETRY_MIN_GAP_MS later is a retry, not a reply. Anything else should be
	 * treated as a request.
	 */
	bool isExpectedReply(const SCSPacket &Packet, uint32_t TimeMs, uint32_t WindowMs) const;
	void reset();

private:
	bool matchesPending(const SCSPacket &Reply, uint32_t TimeMs) const;

	bool pendingValid = false;
	u8 pendingInstruction = 0;
	u8 pendingID = 0;
	u8 pendingAddress = 0;
	u8 pendingLength = 0;
	u8 pendingIDCount = 0;
	uint32_t pendingTimeMs = 0;
	u8 pendingIDs[SCSPacket::MAX_PARAMS] = {};
};
