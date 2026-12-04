/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TS_UTIL_H
#define UB320I_TS_UTIL_H
/*
 * Userspace helpers for the one-seg stream the UB320-i produces. The chip
 * sends no PAT (the one-seg PMT is on the fixed PID 0x1fc8), so a recorder has
 * to read the PMT itself and synthesize a PAT for players.
 */
#include <stdint.h>
#include <string.h>

#define UB320I_TS_SIZE        188u
#define UB320I_ONESEG_PMT_PID 0x1fc8u
#define UB320I_PMT_MAX_ES     16u

struct ub320i_pmt_info {
	unsigned int program;
	unsigned int pcr_pid;
	unsigned int es_count;
	unsigned int es_pid[UB320I_PMT_MAX_ES];
	unsigned int es_type[UB320I_PMT_MAX_ES];
};

static inline unsigned int ub320i_ts_crc32(const uint8_t *data, unsigned int len)
{
	unsigned int crc = 0xffffffffu, i;
	int bit;

	for (i = 0; i < len; i++) {
		crc ^= (unsigned int)data[i] << 24;
		for (bit = 0; bit < 8; bit++)
			crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u
						  : (crc << 1);
	}
	return crc;
}

static inline unsigned int ub320i_ts_pid(const uint8_t *p)
{
	return ((unsigned int)(p[1] & 0x1fu) << 8) | p[2];
}

/*
 * Parse a PMT carried whole in one payload-start packet. Returns 0 on success
 * (CRC valid), -1 otherwise (not a PMT start, spans packets, bad CRC).
 */
static inline int
ub320i_parse_pmt_packet(const uint8_t *p, struct ub320i_pmt_info *out)
{
	unsigned int afc, off, start, slen, end, i, info_len;

	if (p[0] != 0x47 || !(p[1] & 0x40u))
		return -1;
	afc = (p[3] >> 4) & 3u;
	if (!(afc & 1u))
		return -1;
	off = 4;
	if (afc & 2u) {
		off += 1u + p[4];
		if (off >= UB320I_TS_SIZE)
			return -1;
	}
	start = off + 1u + p[off];
	if (start + 12u > UB320I_TS_SIZE || p[start] != 0x02)
		return -1;
	slen = ((unsigned int)(p[start + 1] & 0x0fu) << 8) | p[start + 2];
	end = start + 3u + slen;
	if (slen < 13u || end > UB320I_TS_SIZE)
		return -1;
	if (ub320i_ts_crc32(p + start, 3u + slen) != 0u)
		return -1;

	memset(out, 0, sizeof(*out));
	out->program = ((unsigned int)p[start + 3] << 8) | p[start + 4];
	out->pcr_pid = ((unsigned int)(p[start + 8] & 0x1fu) << 8) | p[start + 9];
	info_len = ((unsigned int)(p[start + 10] & 0x0fu) << 8) | p[start + 11];
	i = start + 12u + info_len;
	while (i + 5u <= end - 4u && out->es_count < UB320I_PMT_MAX_ES) {
		unsigned int es_info = ((unsigned int)(p[i + 3] & 0x0fu) << 8) | p[i + 4];

		out->es_type[out->es_count] = p[i];
		out->es_pid[out->es_count] =
			((unsigned int)(p[i + 1] & 0x1fu) << 8) | p[i + 2];
		out->es_count++;
		i += 5u + es_info;
	}
	return 0;
}

/* A one-program PAT pointing at the PMT PID, as a complete TS packet. */
static inline void
ub320i_build_pat_packet(uint8_t pkt[UB320I_TS_SIZE], unsigned int program,
			unsigned int pmt_pid, unsigned int tsid,
			unsigned int continuity)
{
	uint8_t sec[16];
	unsigned int crc;

	sec[0] = 0x00;                         /* table_id: PAT */
	sec[1] = 0xb0;                         /* syntax=1, '0', reserved=11 */
	sec[2] = 13;                           /* section_length */
	sec[3] = (uint8_t)(tsid >> 8);
	sec[4] = (uint8_t)tsid;
	sec[5] = 0xc1;                         /* version 0, current_next 1 */
	sec[6] = 0x00;
	sec[7] = 0x00;
	sec[8] = (uint8_t)(program >> 8);
	sec[9] = (uint8_t)program;
	sec[10] = (uint8_t)(0xe0u | ((pmt_pid >> 8) & 0x1fu));
	sec[11] = (uint8_t)pmt_pid;
	crc = ub320i_ts_crc32(sec, 12);
	sec[12] = (uint8_t)(crc >> 24);
	sec[13] = (uint8_t)(crc >> 16);
	sec[14] = (uint8_t)(crc >> 8);
	sec[15] = (uint8_t)crc;

	memset(pkt, 0xff, UB320I_TS_SIZE);
	pkt[0] = 0x47;
	pkt[1] = 0x40;                         /* payload_unit_start, PID 0 */
	pkt[2] = 0x00;
	pkt[3] = (uint8_t)(0x10u | (continuity & 0x0fu));
	pkt[4] = 0x00;                         /* pointer_field */
	memcpy(pkt + 5, sec, sizeof(sec));
}

/*
 * Recorder core: wait for the PMT, then pass through the PMT/PCR/ES packets
 * with a synthesized PAT inserted at the start and every PAT_INTERVAL packets.
 */
#define UB320I_PAT_INTERVAL 25u

struct ub320i_recorder {
	int have_pmt;
	struct ub320i_pmt_info pmt;
	unsigned int pat_cc;
	unsigned int since_pat;
	unsigned long long packets_out;
	unsigned long long pat_out;
	unsigned long long dropped;
	/* output callback */
	void (*write)(void *ctx, const uint8_t *pkt);
	void *write_ctx;
	/* optional: called once when the PMT is first parsed */
	void (*on_pmt)(void *ctx, const struct ub320i_pmt_info *pmt);
	void *on_pmt_ctx;
};

static inline int ub320i_recorder_keeps(const struct ub320i_recorder *r,
					unsigned int pid)
{
	unsigned int i;

	if (pid == UB320I_ONESEG_PMT_PID || pid == r->pmt.pcr_pid)
		return 1;
	for (i = 0; i < r->pmt.es_count; i++)
		if (r->pmt.es_pid[i] == pid)
			return 1;
	return 0;
}

static inline void ub320i_recorder_emit(struct ub320i_recorder *r,
					const uint8_t *pkt)
{
	r->write(r->write_ctx, pkt);
	r->packets_out++;
	r->since_pat++;
}

static inline void ub320i_recorder_pat(struct ub320i_recorder *r)
{
	uint8_t pat[UB320I_TS_SIZE];

	ub320i_build_pat_packet(pat, r->pmt.program, UB320I_ONESEG_PMT_PID,
				1u, r->pat_cc++);
	r->write(r->write_ctx, pat);
	r->pat_out++;
	r->since_pat = 0;
}

static inline void ub320i_recorder_feed(struct ub320i_recorder *r,
					const uint8_t *pkt)
{
	unsigned int pid;

	if (pkt[0] != 0x47)
		return;
	pid = ub320i_ts_pid(pkt);

	if (!r->have_pmt) {
		if (pid == UB320I_ONESEG_PMT_PID &&
		    ub320i_parse_pmt_packet(pkt, &r->pmt) == 0) {
			r->have_pmt = 1;
			if (r->on_pmt)
				r->on_pmt(r->on_pmt_ctx, &r->pmt);
			ub320i_recorder_pat(r);
			ub320i_recorder_emit(r, pkt);
		} else {
			r->dropped++;
		}
		return;
	}
	if (!ub320i_recorder_keeps(r, pid)) {
		r->dropped++;
		return;
	}
	if (r->since_pat >= UB320I_PAT_INTERVAL)
		ub320i_recorder_pat(r);
	ub320i_recorder_emit(r, pkt);
}

#endif /* UB320I_TS_UTIL_H */
