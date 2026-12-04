/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_ts_pat.h"

/* A real, already-descrambled PMT packet from the committed capture. */
static const unsigned char real_pmt[188] = {
	0x47, 0x7f, 0xc8, 0x19, 0x00, 0x02, 0xb0, 0x60, 0x05, 0x98, 0xf5, 0x00,
	0x00, 0xe2, 0x00, 0xf0, 0x03, 0xc1, 0x01, 0x88, 0x1b, 0xe2, 0x81, 0xf0,
	0x03, 0x52, 0x01, 0x81, 0x0f, 0xe2, 0x83, 0xf0, 0x03, 0x52, 0x01, 0x83,
	0x06, 0xe2, 0x87, 0xf0, 0x08, 0x52, 0x01, 0x87, 0xfd, 0x03, 0x00, 0x12,
	0xad, 0x0d, 0xe9, 0x80, 0xf0, 0x0f, 0x52, 0x01, 0x80, 0xfd, 0x0a, 0x00,
	0x0d, 0x3f, 0x2f, 0x00, 0x0c, 0x00, 0x00, 0xff, 0xbf, 0x0d, 0xe9, 0x89,
	0xf0, 0x03, 0x52, 0x01, 0x89, 0x0d, 0xe9, 0x8a, 0xf0, 0x03, 0x52, 0x01,
	0x8a, 0x0d, 0xe9, 0x8b, 0xf0, 0x0a, 0x52, 0x01, 0x8b, 0xfd, 0x05, 0x00,
	0x0d, 0x1f, 0xff, 0xbf, 0xa2, 0x77, 0x3e, 0x35, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

static void make_pmt(unsigned char p[188], unsigned int program)
{
	unsigned char sec[32];
	unsigned int n = 0, crc;

	sec[n++] = 0x02; sec[n++] = 0xb0; sec[n++] = 0;
	sec[n++] = (unsigned char)(program >> 8); sec[n++] = (unsigned char)program;
	sec[n++] = 0xc1; sec[n++] = 0; sec[n++] = 0;
	sec[n++] = 0xe1; sec[n++] = 0x01; sec[n++] = 0xf0; sec[n++] = 0x00;
	sec[n++] = 0x1b; sec[n++] = 0xe1; sec[n++] = 0x81; sec[n++] = 0xf0; sec[n++] = 0x00;
	sec[2] = (unsigned char)(n + 4 - 3);
	crc = ub320i_ts_crc32_mpeg(sec, n);
	sec[n++] = (unsigned char)(crc >> 24); sec[n++] = (unsigned char)(crc >> 16);
	sec[n++] = (unsigned char)(crc >> 8);  sec[n++] = (unsigned char)crc;
	memset(p, 0xff, 188);
	p[0] = 0x47; p[1] = 0x5f; p[2] = 0xc8; p[3] = 0x10; p[4] = 0x00;
	memcpy(p + 5, sec, n);
}

static void test_learns_program_from_real_pmt(void)
{
	struct ub320i_pat_synth s = { 0 };

	ub320i_pat_synth_observe(&s, real_pmt);
	assert(s.have_program && s.program == 0x0598 && s.pmt_seen == 1);
}

static void test_rejects_bad_pmts(void)
{
	struct ub320i_pat_synth s = { 0 };
	unsigned char p[188];

	make_pmt(p, 0x1234);
	ub320i_pat_synth_observe(&s, p);
	assert(s.have_program && s.program == 0x1234);

	memset(&s, 0, sizeof(s));
	make_pmt(p, 0x1234); p[12] ^= 1;                 /* corrupted CRC */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[2] = 0xc9;                /* wrong PID */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[5] = 0x42;                /* wrong table_id */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[1] &= (unsigned char)~0x40; /* continuation */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[0] = 0xc7;                /* bad sync */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[3] = 0x20;                /* no payload */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[6] = 0xbf; p[7] = 0xff;   /* spans packets */
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x1234); p[4] = 0xff;                /* pointer off the end */
	ub320i_pat_synth_observe(&s, p);
	assert(!s.have_program && s.pmt_seen == 0);
	ub320i_pat_synth_observe(NULL, p);
	ub320i_pat_synth_observe(&s, NULL);

	/* A new PMT (channel change) replaces the program. */
	make_pmt(p, 0x0001);
	ub320i_pat_synth_observe(&s, p);
	make_pmt(p, 0x0002);
	ub320i_pat_synth_observe(&s, p);
	assert(s.program == 0x0002 && s.pmt_seen == 2);
}

static void test_pat_cadence_and_packet(void)
{
	struct ub320i_pat_synth s = { 0 };
	struct ub320i_ts_psi_oracle oracle = { 0 };
	unsigned char pat[188];
	unsigned int i, injected_at = 0;

	/* Never due before the program is known. */
	for (i = 0; i < 100; i++)
		ub320i_pat_synth_note_forwarded(&s);
	assert(!ub320i_pat_synth_due(&s));

	ub320i_pat_synth_observe(&s, real_pmt);
	assert(ub320i_pat_synth_due(&s)); /* 100 forwarded already */
	ub320i_pat_synth_build(&s, pat);
	assert(s.since_pat == 0 && s.injected == 1);
	assert(!ub320i_pat_synth_due(&s));

	/* The packet is a valid PAT for PID 0 pointing at PMT PID 0x1fc8. */
	assert(pat[0] == 0x47 && (pat[1] & 0x40) && pat[2] == 0x00);
	assert(((pat[3] >> 4) & 3) == 1 && (pat[3] & 0x0f) == 0);
	assert(pat[4] == 0x00 && pat[5] == 0x00);
	assert(ub320i_ts_crc32_mpeg(pat + 5, 16) == 0);
	assert(pat[13] == 0x05 && pat[14] == 0x98);
	assert((((pat[15] & 0x1f) << 8) | pat[16]) == 0x1fc8);
	assert(pat[22] == 0xff && pat[187] == 0xff);
	ub320i_ts_psi_oracle_observe(&oracle, pat);
	assert(oracle.sections == 1 && oracle.crc_ok == 1);

	/* Due exactly every INTERVAL forwarded packets; continuity increments. */
	for (i = 1; i <= 2 * UB320I_PAT_SYNTH_INTERVAL + 3; i++) {
		ub320i_pat_synth_note_forwarded(&s);
		if (ub320i_pat_synth_due(&s)) {
			ub320i_pat_synth_build(&s, pat);
			assert((pat[3] & 0x0f) == (s.injected - 1) % 16);
			if (!injected_at)
				injected_at = i;
		}
	}
	assert(injected_at == UB320I_PAT_SYNTH_INTERVAL);
	assert(s.injected == 3);

	/* Continuity wraps at 16. */
	for (i = 0; i < 20; i++)
		ub320i_pat_synth_build(&s, pat);
	assert((pat[3] & 0x0f) == (s.injected - 1) % 16);
}

int main(void)
{
	test_learns_program_from_real_pmt();
	test_rejects_bad_pmts();
	test_pat_cadence_and_packet();
	puts("UB320-i PAT synthesis tests: PASS");
	return 0;
}
