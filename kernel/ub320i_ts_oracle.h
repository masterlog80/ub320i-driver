/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TS_ORACLE_H
#define UB320I_TS_ORACLE_H
/*
 * Decryption-correctness oracle for diagnostics.
 *
 * The 188-byte TS header and the first payload bytes of a record are not
 * enough to tell whether the AES-transformed payload is right, but PID 0 is
 * required to carry PAT sections, whose first bytes are rigid: at a payload
 * unit start the byte after the pointer_field is table_id 0x00 and the next
 * byte has section_syntax_indicator=1, '0', reserved='11' (high nibble 0xB).
 * Garbage that passes that check has odds of roughly one in a million per
 * packet, so a nonzero pat_start_ok count means the stream is decoded
 * correctly end to end, and pat_start>0 with pat_start_ok==0 points at the
 * payload transform (session/key/mode) rather than at USB or filtering.
 *
 * This only counts; it never alters or drops a packet.
 */
#include "ub320i_ts_sink.h"

#define UB320I_TS_ORACLE_PACKET_SIZE 188u

struct ub320i_ts_pat_oracle {
	ub320i_tssink_u64 pat_packets;      /* PID 0 packets with a payload */
	ub320i_tssink_u64 pat_start;        /* ... with payload_unit_start */
	ub320i_tssink_u64 pat_start_ok;     /* ... that look like a PAT section */
	ub320i_tssink_u64 pat_start_bad;    /* ... that do not */
};

static inline void
ub320i_ts_pat_oracle_observe(struct ub320i_ts_pat_oracle *oracle,
			     const ub320i_tssink_u8 packet[188])
{
	unsigned int pid, afc, offset, pointer, section;

	if (!oracle || !packet || packet[0] != 0x47)
		return;

	pid = ((unsigned int)(packet[1] & 0x1fu) << 8) | packet[2];
	if (pid != 0)
		return;

	afc = (packet[3] >> 4) & 0x3u;
	if (!(afc & 0x1u))
		return; /* no payload */

	offset = 4;
	if (afc & 0x2u) {
		offset += 1u + packet[4];
		if (offset >= UB320I_TS_ORACLE_PACKET_SIZE)
			return;
	}
	oracle->pat_packets++;

	if (!(packet[1] & 0x40u))
		return; /* continuation: section bytes are not at a fixed offset */

	oracle->pat_start++;
	pointer = packet[offset];
	section = offset + 1u + pointer;
	if (section + 1u >= UB320I_TS_ORACLE_PACKET_SIZE) {
		oracle->pat_start_bad++;
		return;
	}

	if (packet[section] == 0x00 && (packet[section + 1] & 0xf0u) == 0xb0u)
		oracle->pat_start_ok++;
	else
		oracle->pat_start_bad++;
}

#endif /* UB320I_TS_ORACLE_H */
