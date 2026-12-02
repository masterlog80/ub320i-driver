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

int main(void)
{
	test_valid_pat_start();
	test_garbage_and_non_pat_are_not_ok();
	puts("UB320-i TS PAT oracle tests: PASS");
	return 0;
}
