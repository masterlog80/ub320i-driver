/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_ts_oracle.h"

static void make_packet(unsigned char p[188], unsigned int pid, int pusi,
			unsigned int afc)
{
	memset(p, 0xff, 188);
	p[0] = 0x47;
	p[1] = (unsigned char)(((pusi ? 0x40 : 0x00) | ((pid >> 8) & 0x1f)));
	p[2] = (unsigned char)(pid & 0xff);
	p[3] = (unsigned char)((afc << 4) | 0x00);
}

static void test_valid_pat_start(void)
{
	struct ub320i_ts_pat_oracle o = { 0 };
	unsigned char p[188];

	make_packet(p, 0, 1, 1);
	p[4] = 0x00;            /* pointer_field */
	p[5] = 0x00;            /* table_id: PAT */
	p[6] = 0xb0;            /* syntax=1, 0, reserved=11, length high */
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_packets == 1 && o.pat_start == 1);
	assert(o.pat_start_ok == 1 && o.pat_start_bad == 0);

	/* A pointer_field shifts the section start. */
	make_packet(p, 0, 1, 1);
	p[4] = 0x03;
	p[8] = 0x00;
	p[9] = 0xb1;
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_start_ok == 2 && o.pat_start_bad == 0);

	/* An adaptation field before the payload is skipped. */
	make_packet(p, 0, 1, 3);
	p[4] = 0x02;            /* adaptation_field_length */
	p[5] = 0x00; p[6] = 0x00;
	p[7] = 0x00;            /* pointer_field */
	p[8] = 0x00;
	p[9] = 0xb0;
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_start_ok == 3 && o.pat_packets == 3);
}

static void test_garbage_and_non_pat_are_not_ok(void)
{
	struct ub320i_ts_pat_oracle o = { 0 };
	unsigned char p[188];

	/* PAT PID with a wrong table_id / syntax nibble counts as bad. */
	make_packet(p, 0, 1, 1);
	p[4] = 0x00; p[5] = 0x42; p[6] = 0xb0;
	ub320i_ts_pat_oracle_observe(&o, p);
	make_packet(p, 0, 1, 1);
	p[4] = 0x00; p[5] = 0x00; p[6] = 0x30;
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_start == 2 && o.pat_start_ok == 0 && o.pat_start_bad == 2);

	/* pointer_field running off the end is bad, not a crash. */
	make_packet(p, 0, 1, 1);
	p[4] = 0xff;
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_start_bad == 3);

	/* Not PID 0, no payload, continuation, wrong sync: ignored or partial. */
	make_packet(p, 0x0011, 1, 1);
	ub320i_ts_pat_oracle_observe(&o, p);
	make_packet(p, 0, 1, 2);
	ub320i_ts_pat_oracle_observe(&o, p);
	make_packet(p, 0, 0, 1);
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_packets == 4 && o.pat_start == 3);
	make_packet(p, 0, 1, 1);
	p[0] = 0xc7;
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_packets == 4);

	/* Oversized adaptation field and NULL arguments are safe. */
	make_packet(p, 0, 1, 3);
	p[4] = 0xb7;
	ub320i_ts_pat_oracle_observe(&o, p);
	assert(o.pat_packets == 4);
	ub320i_ts_pat_oracle_observe(NULL, p);
	ub320i_ts_pat_oracle_observe(&o, NULL);
}

static unsigned int crc32_ref(const unsigned char *p, unsigned int n)
{
	return ub320i_ts_crc32_mpeg(p, n);
}

/* Build a packet carrying one short PSI section with a correct CRC. */
static void make_psi_packet(unsigned char p[188], unsigned int pid,
			    unsigned int table_id, unsigned int body_len)
{
	unsigned int section_len = body_len + 4; /* + CRC32 */
	unsigned int crc, i;

	memset(p, 0xff, 188);
	p[0] = 0x47;
	p[1] = (unsigned char)(0x40 | ((pid >> 8) & 0x1f));
	p[2] = (unsigned char)(pid & 0xff);
	p[3] = 0x10;
	p[4] = 0x00; /* pointer_field */
	p[5] = (unsigned char)table_id;
	p[6] = (unsigned char)(0xb0 | ((section_len >> 8) & 0x0f));
	p[7] = (unsigned char)(section_len & 0xff);
	for (i = 0; i < body_len; i++)
		p[8 + i] = (unsigned char)(i * 13u + 1u);
	crc = crc32_ref(p + 5, 3 + body_len);
	p[8 + body_len + 0] = (unsigned char)(crc >> 24);
	p[8 + body_len + 1] = (unsigned char)(crc >> 16);
	p[8 + body_len + 2] = (unsigned char)(crc >> 8);
	p[8 + body_len + 3] = (unsigned char)crc;
}

static void test_psi_crc_oracle(void)
{
	struct ub320i_ts_psi_oracle o = { 0 };
	unsigned char p[188];
	unsigned long long base;

	/* The MPEG-2 CRC32 of "123456789" is the standard check value. */
	assert(ub320i_ts_crc32_mpeg((const unsigned char *)"123456789", 9) ==
	       0x0376e6e7u);

	make_psi_packet(p, 0x1fc8, 0x02, 80);
	ub320i_ts_psi_oracle_observe(&o, p);
	assert(o.sections == 1 && o.crc_ok == 1 && o.crc_bad == 0);

	/* One flipped bit anywhere in the section is detected. */
	p[40] ^= 0x04;
	ub320i_ts_psi_oracle_observe(&o, p);
	assert(o.sections == 2 && o.crc_ok == 1 && o.crc_bad == 1);

	/* Wrong-key style garbage never validates. */
	make_psi_packet(p, 0x0010, 0x40, 60);
	{
		unsigned int i;

		for (i = 4; i < 188; i++)
			p[i] ^= 0x39;
	}
	ub320i_ts_psi_oracle_observe(&o, p);
	assert(o.crc_ok == 1);
	base = o.sections; /* garbage may or may not parse as a short section */

	/* Non-PSI PIDs, continuation packets, no-payload and bad sync are skipped. */
	make_psi_packet(p, 0x0181, 0x02, 40);
	ub320i_ts_psi_oracle_observe(&o, p);
	make_psi_packet(p, 0x1fc8, 0x02, 40);
	p[1] &= (unsigned char)~0x40;
	ub320i_ts_psi_oracle_observe(&o, p);
	make_psi_packet(p, 0x1fc8, 0x02, 40);
	p[3] = 0x20;
	ub320i_ts_psi_oracle_observe(&o, p);
	make_psi_packet(p, 0x1fc8, 0x02, 40);
	p[0] = 0xc7;
	ub320i_ts_psi_oracle_observe(&o, p);
	assert(o.sections == base);

	/* A section that spans packets is not examined; extreme lengths are safe. */
	make_psi_packet(p, 0x0011, 0x42, 40);
	p[6] = 0xbf;
	p[7] = 0xff;
	ub320i_ts_psi_oracle_observe(&o, p);
	p[4] = 0xff;
	ub320i_ts_psi_oracle_observe(&o, p);
	assert(o.sections == base);

	/* Adaptation field before the payload is honored. */
	memset(p, 0xff, 188);
	make_psi_packet(p, 0x0014, 0x73, 6);
	{
		unsigned char q[188];

		memset(q, 0xff, sizeof(q));
		q[0] = 0x47; q[1] = 0x40; q[2] = 0x14; q[3] = 0x30;
		q[4] = 0x02; q[5] = 0x00; q[6] = 0x00;     /* adaptation field */
		memcpy(q + 7, p + 4, 181);                 /* pointer + section */
		ub320i_ts_psi_oracle_observe(&o, q);
		assert(o.sections == base + 1 && o.crc_ok == 2);
	}
	ub320i_ts_psi_oracle_observe(NULL, p);
	ub320i_ts_psi_oracle_observe(&o, NULL);
}

int main(void)
{
	test_valid_pat_start();
	test_garbage_and_non_pat_are_not_ok();
	test_psi_crc_oracle();
	puts("UB320-i TS PAT oracle tests: PASS");
	return 0;
}
