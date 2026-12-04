/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TS_PAT_H
#define UB320I_TS_PAT_H
/*
 * PAT synthesis for the one-seg stream.
 *
 * The UB320-i never sends a PAT (PID 0): the Windows capture and the Linux
 * driver both see only the PMT on the fixed one-seg PID 0x1fc8. DVB tools
 * (dvbv5-scan, ffmpeg, tvheadend) expect a PAT, so the driver learns the
 * program number from the PMT and injects a one-program PAT into the demux
 * every UB320I_PAT_SYNTH_INTERVAL forwarded packets (~100 ms at one-seg rates).
 * Injected packets are never counted by the oracles.
 */
#include "ub320i_ts_oracle.h"

#define UB320I_PAT_SYNTH_PMT_PID   0x1fc8u
#define UB320I_PAT_SYNTH_INTERVAL  25u
#define UB320I_PAT_SYNTH_TSID      1u

struct ub320i_pat_synth {
	unsigned int have_program;
	unsigned int program;
	unsigned int continuity;
	unsigned int since_pat;
	ub320i_tssink_u64 injected;
	ub320i_tssink_u64 pmt_seen;
};

/*
 * Learn the program number from a PMT that fits in one payload-start packet
 * with a valid CRC32. Anything else is ignored.
 */
static inline void
ub320i_pat_synth_observe(struct ub320i_pat_synth *s,
			 const ub320i_tssink_u8 packet[188])
{
	unsigned int afc, offset, start, length;

	if (!s || !packet || packet[0] != 0x47 || !(packet[1] & 0x40u))
		return;
	if ((((unsigned int)(packet[1] & 0x1fu) << 8) | packet[2]) !=
	    UB320I_PAT_SYNTH_PMT_PID)
		return;
	afc = (packet[3] >> 4) & 0x3u;
	if (!(afc & 0x1u))
		return;
	offset = 4;
	if (afc & 0x2u) {
		offset += 1u + packet[4];
		if (offset >= UB320I_TS_ORACLE_PACKET_SIZE)
			return;
	}
	start = offset + 1u + packet[offset];
	if (start + 8u > UB320I_TS_ORACLE_PACKET_SIZE || packet[start] != 0x02)
		return;
	length = 3u + (((unsigned int)(packet[start + 1] & 0x0fu) << 8) |
		       packet[start + 2]);
	if (length < 13u || start + length > UB320I_TS_ORACLE_PACKET_SIZE)
		return;
	if (ub320i_ts_crc32_mpeg(packet + start, length) != 0u)
		return;

	s->program = ((unsigned int)packet[start + 3] << 8) | packet[start + 4];
	s->have_program = 1;
	s->pmt_seen++;
}

static inline int ub320i_pat_synth_due(const struct ub320i_pat_synth *s)
{
	return s && s->have_program &&
	       s->since_pat >= UB320I_PAT_SYNTH_INTERVAL;
}

/* Build the next PAT packet (continuity counter advances). */
static inline void
ub320i_pat_synth_build(struct ub320i_pat_synth *s,
		       ub320i_tssink_u8 packet[188])
{
	ub320i_tssink_u8 sec[16];
	unsigned int crc, i;

	sec[0] = 0x00;                         /* table_id: PAT */
	sec[1] = 0xb0;                         /* syntax=1, '0', reserved=11 */
	sec[2] = 13;                           /* section_length */
	sec[3] = (ub320i_tssink_u8)(UB320I_PAT_SYNTH_TSID >> 8);
	sec[4] = (ub320i_tssink_u8)UB320I_PAT_SYNTH_TSID;
	sec[5] = 0xc1;                         /* version 0, current_next 1 */
	sec[6] = 0x00;
	sec[7] = 0x00;
	sec[8] = (ub320i_tssink_u8)(s->program >> 8);
	sec[9] = (ub320i_tssink_u8)s->program;
	sec[10] = (ub320i_tssink_u8)(0xe0u | ((UB320I_PAT_SYNTH_PMT_PID >> 8) & 0x1fu));
	sec[11] = (ub320i_tssink_u8)UB320I_PAT_SYNTH_PMT_PID;
	crc = ub320i_ts_crc32_mpeg(sec, 12);
	sec[12] = (ub320i_tssink_u8)(crc >> 24);
	sec[13] = (ub320i_tssink_u8)(crc >> 16);
	sec[14] = (ub320i_tssink_u8)(crc >> 8);
	sec[15] = (ub320i_tssink_u8)crc;

	for (i = 0; i < 188; i++)
		packet[i] = 0xff;
	packet[0] = 0x47;
	packet[1] = 0x40;                      /* payload_unit_start, PID 0 */
	packet[2] = 0x00;
	packet[3] = (ub320i_tssink_u8)(0x10u | (s->continuity & 0x0fu));
	packet[4] = 0x00;                      /* pointer_field */
	for (i = 0; i < sizeof(sec); i++)
		packet[5 + i] = sec[i];

	s->continuity = (s->continuity + 1u) & 0x0fu;
	s->since_pat = 0;
	s->injected++;
}

static inline void ub320i_pat_synth_note_forwarded(struct ub320i_pat_synth *s)
{
	if (s && s->since_pat < 0xffffffffu)
		s->since_pat++;
}

#endif /* UB320I_TS_PAT_H */
