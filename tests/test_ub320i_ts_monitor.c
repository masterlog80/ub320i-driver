/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_ts_monitor.h"

static void packet_payload(ub320i_tsmon_u8 p[188], unsigned int pid,
			   unsigned int cc)
{
	memset(p, 0xff, 188);
	p[0] = 0x47;
	p[1] = (pid >> 8) & 0x1f;
	p[2] = pid & 0xff;
	p[3] = 0x10 | (cc & 0x0f);
}

static void test_payload_continuity_and_wrap(void)
{
	struct ub320i_ts_monitor m;
	ub320i_tsmon_u8 p[188], event = 0xff;

	ub320i_ts_monitor_reset(&m);
	packet_payload(p, 0x100, 14);
	assert(ub320i_ts_monitor_push(&m, p, sizeof(p), &event) == 0);
	assert(event == 0);
	packet_payload(p, 0x100, 15);
	assert(ub320i_ts_monitor_push(&m, p, sizeof(p), &event) == 0);
	assert(event == 0);
	packet_payload(p, 0x100, 0);
	assert(ub320i_ts_monitor_push(&m, p, sizeof(p), &event) == 0);
	assert(event == 0);
	assert(m.stats.packets == 3);
	assert(m.stats.payload_packets == 3);
	assert(m.stats.continuity_gaps == 0);
}

static void test_gap_and_repeated_counter_are_distinct(void)
{
	struct ub320i_ts_monitor m;
	ub320i_tsmon_u8 p[188], event;

	ub320i_ts_monitor_reset(&m);
	packet_payload(p, 0x101, 2);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	packet_payload(p, 0x101, 4);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == UB320I_TS_EVENT_CONTINUITY_GAP);
	packet_payload(p, 0x101, 4);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == UB320I_TS_EVENT_REPEATED_CC);
	assert(m.stats.continuity_gaps == 1);
	assert(m.stats.repeated_continuity == 1);
}

static void test_adaptation_only_does_not_advance_payload_counter(void)
{
	struct ub320i_ts_monitor m;
	ub320i_tsmon_u8 p[188], event;

	ub320i_ts_monitor_reset(&m);
	packet_payload(p, 0x120, 6);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);

	memset(p, 0xff, sizeof(p));
	p[0] = 0x47;
	p[1] = 0x01;
	p[2] = 0x20;
	p[3] = 0x20 | 6;
	p[4] = 183;
	p[5] = 0x00; /* no optional adaptation fields */
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == 0);

	packet_payload(p, 0x120, 7);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == 0);
	assert(m.stats.adaptation_only_packets == 1);
	assert(m.stats.continuity_gaps == 0);
}

static void test_explicit_discontinuity_resets_expectation(void)
{
	struct ub320i_ts_monitor m;
	ub320i_tsmon_u8 p[188], event;

	ub320i_ts_monitor_reset(&m);
	packet_payload(p, 0x130, 1);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);

	memset(p, 0xff, sizeof(p));
	p[0] = 0x47;
	p[1] = 0x01;
	p[2] = 0x30;
	p[3] = 0x30 | 9;
	p[4] = 1;
	p[5] = 0x80; /* discontinuity_indicator */
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == UB320I_TS_EVENT_DISCONTINUITY);

	packet_payload(p, 0x130, 10);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == 0);
	assert(m.stats.explicit_discontinuities == 1);
	assert(m.stats.continuity_gaps == 0);
}

static void test_error_and_scrambling_accounting(void)
{
	struct ub320i_ts_monitor m;
	ub320i_tsmon_u8 p[188], event;

	ub320i_ts_monitor_reset(&m);
	packet_payload(p, 0x140, 0);
	p[1] |= 0x80;
	p[3] |= 0x80;
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(event == (UB320I_TS_EVENT_TRANSPORT_ERROR |
			 UB320I_TS_EVENT_SCRAMBLED));
	assert(m.stats.transport_error_packets == 1);
	assert(m.stats.scrambled_packets == 1);
}

static void test_null_pid_and_invalid_input(void)
{
	struct ub320i_ts_monitor m;
	struct ub320i_ts_monitor before;
	ub320i_tsmon_u8 p[188], event = 0xa5;

	ub320i_ts_monitor_reset(&m);
	packet_payload(p, UB320I_TS_NULL_PID, 0);
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == 0);
	assert(m.pid[UB320I_TS_NULL_PID].have_payload_cc == 0);
	assert(m.stats.payload_packets == 1);

	before = m;
	p[0] = 0;
	assert(ub320i_ts_monitor_push(&m, p, 188, &event) == -EBADMSG);
	assert(event == 0);
	assert(memcmp(&m, &before, sizeof(m)) == 0);
}

int main(void)
{
	test_payload_continuity_and_wrap();
	test_gap_and_repeated_counter_are_distinct();
	test_adaptation_only_does_not_advance_payload_counter();
	test_explicit_discontinuity_resets_expectation();
	test_error_and_scrambling_accounting();
	test_null_pid_and_invalid_input();

	puts("UB320-i MPEG-TS monitor tests: PASS");
	return 0;
}
