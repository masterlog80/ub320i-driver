/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../tools/ub320i_ts_util.h"

/* Build a PMT packet: program 0x0598, PCR 0x0200, ES 0x1b/0x0281 + 0x0f/0x0283. */
static void make_pmt(uint8_t p[188], unsigned int prefix_af)
{
	uint8_t sec[40];
	unsigned int n = 0, crc, off = 4;

	sec[n++] = 0x02; sec[n++] = 0xb0; sec[n++] = 0; /* length patched below */
	sec[n++] = 0x05; sec[n++] = 0x98;
	sec[n++] = 0xc1; sec[n++] = 0; sec[n++] = 0;
	sec[n++] = 0xe2; sec[n++] = 0x00;               /* PCR PID 0x0200 */
	sec[n++] = 0xf0; sec[n++] = 0x00;               /* program_info_length 0 */
	sec[n++] = 0x1b; sec[n++] = 0xe2; sec[n++] = 0x81; sec[n++] = 0xf0; sec[n++] = 0x00;
	sec[n++] = 0x0f; sec[n++] = 0xe2; sec[n++] = 0x83; sec[n++] = 0xf0; sec[n++] = 0x00;
	sec[2] = (uint8_t)(n + 4 - 3);
	crc = ub320i_ts_crc32(sec, n);
	sec[n++] = (uint8_t)(crc >> 24); sec[n++] = (uint8_t)(crc >> 16);
	sec[n++] = (uint8_t)(crc >> 8);  sec[n++] = (uint8_t)crc;

	memset(p, 0xff, 188);
	p[0] = 0x47; p[1] = 0x5f; p[2] = 0xc8;          /* PUSI, PID 0x1fc8 */
	p[3] = prefix_af ? 0x30 : 0x10;
	if (prefix_af) {
		p[4] = (uint8_t)prefix_af;
		memset(p + 5, 0x00, prefix_af);
		off = 5 + prefix_af;
	}
	p[off] = 0x00;                                   /* pointer_field */
	memcpy(p + off + 1, sec, n);
}

static void test_parse_pmt(void)
{
	struct ub320i_pmt_info info;
	uint8_t p[188];

	make_pmt(p, 0);
	assert(ub320i_parse_pmt_packet(p, &info) == 0);
	assert(info.program == 0x0598 && info.pcr_pid == 0x0200);
	assert(info.es_count == 2);
	assert(info.es_type[0] == 0x1b && info.es_pid[0] == 0x0281);
	assert(info.es_type[1] == 0x0f && info.es_pid[1] == 0x0283);

	/* Adaptation field before the payload is skipped. */
	make_pmt(p, 7);
	assert(ub320i_parse_pmt_packet(p, &info) == 0 && info.es_count == 2);

	/* Corrupted CRC, wrong table, continuation, wrong sync are rejected. */
	make_pmt(p, 0); p[20] ^= 1;
	assert(ub320i_parse_pmt_packet(p, &info) != 0);
	make_pmt(p, 0); p[5] = 0x42;
	assert(ub320i_parse_pmt_packet(p, &info) != 0);
	make_pmt(p, 0); p[1] &= (uint8_t)~0x40;
	assert(ub320i_parse_pmt_packet(p, &info) != 0);
	make_pmt(p, 0); p[0] = 0xc7;
	assert(ub320i_parse_pmt_packet(p, &info) != 0);
	/* A section that would run past the packet is refused, not read. */
	make_pmt(p, 0); p[7] = 0xff; p[6] = 0xbf;
	assert(ub320i_parse_pmt_packet(p, &info) != 0);
	make_pmt(p, 0); p[4] = 0xff;
	assert(ub320i_parse_pmt_packet(p, &info) != 0);
}

static void test_pat_builder(void)
{
	uint8_t pat[188];

	ub320i_build_pat_packet(pat, 0x0598, 0x1fc8, 1, 5);
	assert(pat[0] == 0x47 && ub320i_ts_pid(pat) == 0 && (pat[1] & 0x40));
	assert((pat[3] & 0x0f) == 5 && ((pat[3] >> 4) & 3) == 1);
	assert(pat[4] == 0x00 && pat[5] == 0x00);
	assert(ub320i_ts_crc32(pat + 5, 3 + 13) == 0);
	assert(pat[13] == 0x05 && pat[14] == 0x98);
	assert(((pat[15] & 0x1f) << 8 | pat[16]) == 0x1fc8);
	assert(pat[22] == 0xff);
	ub320i_build_pat_packet(pat, 1, 0x1fc8, 1, 0x1f);
	assert((pat[3] & 0x0f) == 0x0f); /* continuity wraps to 4 bits */
}

struct collect {
	unsigned int n;
	unsigned int pids[600];
};

static void collect_cb(void *ctx, const uint8_t *pkt)
{
	struct collect *c = ctx;

	if (c->n < 600)
		c->pids[c->n++] = ub320i_ts_pid(pkt);
}

static void test_recorder(void)
{
	struct collect c = { 0 };
	struct ub320i_recorder r = { 0 };
	uint8_t p[188], pmt[188];
	unsigned int i, pats = 0;

	r.write = collect_cb;
	r.write_ctx = &c;
	make_pmt(pmt, 0);

	/* Nothing is written, and nothing crashes, before the PMT is known. */
	memset(p, 0xff, 188);
	p[0] = 0x47; p[1] = 0x42; p[2] = 0x81; p[3] = 0x10;
	ub320i_recorder_feed(&r, p);
	assert(c.n == 0 && r.dropped == 1 && !r.have_pmt);

	/* The PMT arrives: PAT first, then the PMT itself. */
	ub320i_recorder_feed(&r, pmt);
	assert(r.have_pmt && c.n == 2 && c.pids[0] == 0 && c.pids[1] == 0x1fc8);

	/* Kept PIDs pass; others are dropped; a PAT is re-inserted periodically. */
	for (i = 0; i < 100; i++) {
		p[1] = 0x02; p[2] = (uint8_t)(i % 2 ? 0x81 : 0x83);
		ub320i_recorder_feed(&r, p);
		p[1] = 0x01; p[2] = 0x30; /* not kept */
		ub320i_recorder_feed(&r, p);
	}
	for (i = 0; i < c.n; i++)
		pats += c.pids[i] == 0;
	assert(pats >= 4 && pats <= 6);
	assert(r.dropped == 1 + 100);
	for (i = 0; i < c.n; i++)
		assert(c.pids[i] != 0x0130);
}

int main(void)
{
	test_parse_pmt();
	test_pat_builder();
	test_recorder();
	puts("UB320-i TS utilities tests: PASS");
	return 0;
}
