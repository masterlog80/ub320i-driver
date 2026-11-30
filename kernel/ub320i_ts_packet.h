/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TS_PACKET_H
#define UB320I_TS_PACKET_H

/*
 * Structural MPEG-TS packet parser for the downstream type-0x11 pipeline.
 *
 * This validates packet framing and adaptation-field bounds only. It does
 * not establish that decrypted UB320-i records are MPEG-TS, verify PSI/PES,
 * continuity counters, PCR timing, or signal quality. No USB/DVB side effects.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_ts_u8;
typedef u16 ub320i_ts_u16;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t ub320i_ts_u8;
typedef uint16_t ub320i_ts_u16;
#endif

#define UB320I_TS_PACKET_SIZE 188u
#define UB320I_TS_SYNC_BYTE   0x47u
#define UB320I_TS_NULL_PID    0x1fffu

struct ub320i_ts_packet_info {
	ub320i_ts_u16 pid;
	ub320i_ts_u8 continuity_counter;
	ub320i_ts_u8 scrambling_control;
	ub320i_ts_u8 adaptation_field_control;
	ub320i_ts_u8 transport_error_indicator;
	ub320i_ts_u8 payload_unit_start_indicator;
	ub320i_ts_u8 has_payload;
	ub320i_ts_u8 has_adaptation;
	ub320i_ts_u8 adaptation_flags;
	ub320i_ts_u8 discontinuity_indicator;
	size_t payload_offset;
	size_t payload_length;
};

/*
 * Parse exactly one 188-byte MPEG-TS packet.
 *
 * Returns -EINVAL for invalid arguments, -EMSGSIZE for a non-188-byte input,
 * -EBADMSG for a bad sync byte or malformed adaptation field, and -EPROTO
 * for reserved adaptation_field_control=0. On failure, *info is unchanged.
 */
static inline int
ub320i_ts_packet_parse(const ub320i_ts_u8 *packet, size_t length,
		       struct ub320i_ts_packet_info *info)
{
	struct ub320i_ts_packet_info parsed = { 0 };
	ub320i_ts_u8 afc;
	size_t payload_offset = 4u;
	size_t adaptation_end = 4u;
	size_t cursor;
	ub320i_ts_u8 adaptation_length;

	if (!packet || !info)
		return -EINVAL;
	if (length != UB320I_TS_PACKET_SIZE)
		return -EMSGSIZE;
	if (packet[0] != UB320I_TS_SYNC_BYTE)
		return -EBADMSG;

	afc = (packet[3] >> 4) & 0x03u;
	if (!afc)
		return -EPROTO;

	parsed.pid = (ub320i_ts_u16)(((ub320i_ts_u16)(packet[1] & 0x1fu)
				       << 8) | packet[2]);
	parsed.payload_unit_start_indicator = (packet[1] >> 6) & 1u;
	parsed.transport_error_indicator = (packet[1] >> 7) & 1u;
	parsed.scrambling_control = (packet[3] >> 6) & 0x03u;
	parsed.adaptation_field_control = afc;
	parsed.continuity_counter = packet[3] & 0x0fu;
	parsed.has_payload = afc & 0x01u;
	parsed.has_adaptation = (afc >> 1) & 1u;

	if (parsed.has_adaptation) {
		adaptation_length = packet[4];
		adaptation_end = 5u + adaptation_length;

		if (adaptation_length > 183u)
			return -EBADMSG;
		if (afc == 2u && adaptation_length != 183u)
			return -EBADMSG;
		if (afc == 3u && adaptation_length >= 183u)
			return -EBADMSG;

		if (adaptation_length) {
			ub320i_ts_u8 flags;

			flags = packet[5];
			parsed.adaptation_flags = flags;
			parsed.discontinuity_indicator = (flags >> 7) & 1u;
			cursor = 6u;

			/* PCR and OPCR each occupy six bytes. */
			if (flags & 0x10u) {
				if (cursor + 6u > adaptation_end)
					return -EBADMSG;
				cursor += 6u;
			}
			if (flags & 0x08u) {
				if (cursor + 6u > adaptation_end)
					return -EBADMSG;
				cursor += 6u;
			}
			if (flags & 0x04u) {
				if (cursor + 1u > adaptation_end)
					return -EBADMSG;
				cursor++;
			}
			if (flags & 0x02u) {
				size_t private_length;

				if (cursor + 1u > adaptation_end)
					return -EBADMSG;
				private_length = packet[cursor++];
				if (private_length > adaptation_end - cursor)
					return -EBADMSG;
				cursor += private_length;
			}
			if (flags & 0x01u) {
				size_t extension_length;

				if (cursor + 1u > adaptation_end)
					return -EBADMSG;
				extension_length = packet[cursor++];
				if (extension_length > adaptation_end - cursor)
					return -EBADMSG;
			}
		}
		payload_offset = adaptation_end;
	}

	if (parsed.has_payload) {
		if (payload_offset >= UB320I_TS_PACKET_SIZE)
			return -EBADMSG;
		parsed.payload_offset = payload_offset;
		parsed.payload_length = UB320I_TS_PACKET_SIZE - payload_offset;
	} else {
		parsed.payload_offset = UB320I_TS_PACKET_SIZE;
		parsed.payload_length = 0;
	}

	*info = parsed;
	return 0;
}

#endif /* UB320I_TS_PACKET_H */
