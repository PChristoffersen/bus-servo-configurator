#include "SCSPacket.h"

#include <string.h>

static constexpr u8 BROADCAST_ID = 0xFE;

bool SCSPacketDecoder::feed(u8 Byte, SCSPacket *Packet)
{
	switch (state) {
	case State::Header1:
		if (Byte == 0xFF) state = State::Header2;
		break;
	case State::Header2:
		state = Byte == 0xFF ? State::Id : State::Header1;
		break;
	case State::Id:
		// Extra 0xFF bytes before the ID are tolerated as header padding
		if (Byte != 0xFF) {
			id = Byte;
			state = State::Length;
		}
		break;
	case State::Length:
		length = Byte;
		index = 0;
		state = Byte >= 2 ? State::Data : State::Header1;
		break;
	case State::Data:
		data[index++] = Byte;
		if (index < length) {
			break;
		}
		state = State::Header1;
		{
			u32 sum = id + length;
			for (size_t i = 0; i + 1 < length; i++) {
				sum += data[i];
			}
			if (static_cast<u8>(~sum) != data[length - 1]) {
				return false;
			}
		}
		{
			const size_t paramCount = length - 2U;
			Packet->ID = id;
			Packet->Code = data[0];
			Packet->Truncated = paramCount > SCSPacket::MAX_PARAMS;
			Packet->ParamCount = static_cast<u8>(Packet->Truncated ? SCSPacket::MAX_PARAMS : paramCount);
			memcpy(Packet->Params, &data[1], Packet->ParamCount);
		}
		return true;
	}
	return false;
}

void SCSPacketDecoder::reset()
{
	state = State::Header1;
}

void SCSReplyMatcher::onRequest(const SCSPacket &Request, uint32_t TimeMs)
{
	pendingValid = false;
	if (Request.Truncated) {
		return;
	}
	pendingIDCount = 0;
	if (Request.Code == INST_READ || Request.Code == INST_SYNC_READ) {
		if (Request.ParamCount < 2) {
			return;
		}
		pendingAddress = Request.Params[0];
		pendingLength = Request.Params[1];
		if (Request.Code == INST_SYNC_READ) {
			pendingIDCount = static_cast<u8>(Request.ParamCount - 2);
			memcpy(pendingIDs, &Request.Params[2], pendingIDCount);
		}
	} else if (Request.Code != INST_PING) {
		return;
	}
	pendingValid = true;
	pendingInstruction = Request.Code;
	pendingID = Request.ID;
	pendingTimeMs = TimeMs;
}

bool SCSReplyMatcher::matchesPending(const SCSPacket &Reply, uint32_t TimeMs) const
{
	if (!pendingValid || TimeMs - pendingTimeMs > REPLY_TIMEOUT_MS) {
		return false;
	}
	if (pendingInstruction == INST_SYNC_READ) {
		for (size_t i = 0; i < pendingIDCount; i++) {
			if (pendingIDs[i] == Reply.ID) {
				return true;
			}
		}
		return false;
	}
	return pendingID == Reply.ID ||
		   (pendingInstruction == INST_PING && pendingID == BROADCAST_ID);
}

bool SCSReplyMatcher::isExpectedReply(const SCSPacket &Packet, uint32_t TimeMs,
									  uint32_t WindowMs) const
{
	if (Packet.Truncated || TimeMs - pendingTimeMs > WindowMs || !matchesPending(Packet, TimeMs)) {
		return false;
	}
	const u8 expectedParams = pendingInstruction == INST_PING ? 0 : pendingLength;
	if (Packet.ParamCount != expectedParams) {
		return false;
	}
	// Replies follow within about a millisecond; a later identical packet is a resend
	const bool sameAsRequest = Packet.Code == pendingInstruction &&
		(pendingInstruction == INST_PING ||
		 (pendingInstruction == INST_READ && Packet.Params[0] == pendingAddress &&
		  Packet.Params[1] == pendingLength));
	return !(sameAsRequest && TimeMs - pendingTimeMs >= RETRY_MIN_GAP_MS);
}

bool SCSReplyMatcher::onReply(const SCSPacket &Reply, uint32_t TimeMs, SCSReplyMatch *Match)
{
	if (Reply.Truncated) {
		return false;
	}
	const bool matched = matchesPending(Reply, TimeMs);
	*Match = {};
	Match->ID = Reply.ID;
	if (matched && pendingInstruction != INST_PING && Reply.ParamCount == pendingLength) {
		Match->HasRegisters = true;
		Match->Address = pendingAddress;
		Match->Length = pendingLength;
		Match->Data = Reply.Params;
	}
	// A sync read is answered by several servos; other requests get one reply
	if (matched && pendingInstruction != INST_SYNC_READ) {
		pendingValid = false;
	}
	return true;
}

void SCSReplyMatcher::reset()
{
	pendingValid = false;
}
