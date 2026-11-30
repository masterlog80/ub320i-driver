/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_ts_sink.h"

struct consumer_state {
	unsigned int calls;
	ub320i_tssink_u8 last_pid_hi;
};

static void consume_record(void *context,
			   const ub320i_tssink_u8 record[188])
{
	struct consumer_state *state = context;

	state->calls++;
	state->last_pid_hi = record[1] & 0x1f;
}

static void make_packet(ub320i_tssink_u8 packet[188],
			unsigned int pid, unsigned int cc)
{
	memset(packet, 0xff, 188);
	packet[0] = 0x47;
	packet[1] = (pid >> 8) & 0x1f;
	packet[2] = pid & 0xff;
	packet[3] = 0x10 | (cc & 0x0f);
}

static void test_valid_records_forward_and_account(void)
{
	struct ub320i_ts_sink sink;
	struct consumer_state consumer = { 0 };
	ub320i_tssink_u8 packet[188];

	assert(ub320i_ts_sink_init(&sink, consume_record, &consumer) == 0);
	make_packet(packet, 0x123, 4);
	ub320i_ts_sink_record(&sink, packet);
	make_packet(packet, 0x123, 5);
	ub320i_ts_sink_record(&sink, packet);

	assert(sink.stats.received == 2);
	assert(sink.stats.accepted == 2);
	assert(sink.stats.rejected == 0);
	assert(sink.stats.consumer_calls == 2);
	assert(consumer.calls == 2);
	assert(consumer.last_pid_hi == 1);
	assert(sink.last_parse_error == 0);
	assert(sink.monitor.stats.continuity_gaps == 0);
}

static void test_invalid_record_is_dropped(void)
{
	struct ub320i_ts_sink sink;
	struct consumer_state consumer = { 0 };
	ub320i_tssink_u8 packet[188];

	assert(ub320i_ts_sink_init(&sink, consume_record, &consumer) == 0);
	make_packet(packet, 0x123, 1);
	ub320i_ts_sink_record(&sink, packet);
	packet[0] = 0xc7;
	ub320i_ts_sink_record(&sink, packet);

	assert(sink.stats.received == 2);
	assert(sink.stats.accepted == 1);
	assert(sink.stats.rejected == 1);
	assert(sink.stats.consumer_calls == 1);
	assert(consumer.calls == 1);
	assert(sink.last_parse_error == -EBADMSG);
	assert(sink.monitor.stats.packets == 1);
}

static void test_reset_preserves_consumer_binding(void)
{
	struct ub320i_ts_sink sink;
	struct consumer_state consumer = { 0 };
	ub320i_tssink_u8 packet[188];

	assert(ub320i_ts_sink_init(&sink, consume_record, &consumer) == 0);
	make_packet(packet, 0x124, 8);
	ub320i_ts_sink_record(&sink, packet);
	ub320i_ts_sink_reset(&sink);

	assert(sink.stats.received == 0);
	assert(sink.monitor.stats.packets == 0);
	make_packet(packet, 0x124, 9);
	ub320i_ts_sink_record(&sink, packet);
	assert(consumer.calls == 2);
	assert(sink.stats.accepted == 1);
}

static void test_invalid_init(void)
{
	struct ub320i_ts_sink sink;

	assert(ub320i_ts_sink_init(NULL, consume_record, NULL) == -EINVAL);
	assert(ub320i_ts_sink_init(&sink, NULL, NULL) == -EINVAL);
}

int main(void)
{
	test_valid_records_forward_and_account();
	test_invalid_record_is_dropped();
	test_reset_preserves_consumer_binding();
	test_invalid_init();
	puts("UB320-i validated TS sink tests: PASS");
	return 0;
}
