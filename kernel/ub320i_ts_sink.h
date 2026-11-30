/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TS_SINK_H
#define UB320I_TS_SINK_H

/*
 * Structural validation and accounting gate for transformed 188-byte records.
 *
 * This is a callback adapter for the type-0x11 crypto pipeline. It does not
 * prove that the source is a genuine transport stream: that requires real
 * session-key material and validation against a real capture. Invalid records
 * are counted and dropped. No USB or DVB operations are performed.
 *
 * One instance is for one stream. The owner must serialize init/push/reset
 * and keep the downstream consumer context alive until the pipeline stops.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_tssink_u8;
typedef u64 ub320i_tssink_u64;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t ub320i_tssink_u8;
typedef uint64_t ub320i_tssink_u64;
#endif

#include "ub320i_ts_monitor.h"

typedef void (*ub320i_ts_sink_record_fn)(
		void *context,
		const ub320i_tssink_u8 record[UB320I_TS_PACKET_SIZE]);

struct ub320i_ts_sink_stats {
	ub320i_tssink_u64 received;
	ub320i_tssink_u64 accepted;
	ub320i_tssink_u64 rejected;
	ub320i_tssink_u64 consumer_calls;
};

struct ub320i_ts_sink {
	struct ub320i_ts_monitor monitor;
	struct ub320i_ts_sink_stats stats;
	ub320i_ts_sink_record_fn consume;
	void *consume_context;
	int last_parse_error;
	bool initialized;
};

/*
 * Signature-compatible with the type-0x11 pipeline record callback.
 * Parser failures are counted and dropped; valid packets are accounted
 * before being passed synchronously to the consumer.
 */
static inline void
ub320i_ts_sink_record(void *context,
		      const ub320i_tssink_u8 record[UB320I_TS_PACKET_SIZE])
{
	struct ub320i_ts_sink *sink = context;
	ub320i_tssink_u8 events;
	int ret;

	if (!sink || !sink->initialized || !record)
		return;

	sink->stats.received++;
	ret = ub320i_ts_monitor_push(&sink->monitor, record,
				     UB320I_TS_PACKET_SIZE, &events);
	if (ret) {
		sink->stats.rejected++;
		sink->last_parse_error = ret;
		return;
	}

	sink->stats.accepted++;
	sink->stats.consumer_calls++;
	sink->consume(sink->consume_context, record);
}

/*
 * Initialize the gate. The downstream callback consumes synchronously and
 * must not retain the record pointer after it returns.
 */
static inline int
ub320i_ts_sink_init(struct ub320i_ts_sink *sink,
		    ub320i_ts_sink_record_fn consume,
		    void *consume_context)
{
	if (!sink || !consume)
		return -EINVAL;

	memset(sink, 0, sizeof(*sink));
	ub320i_ts_monitor_reset(&sink->monitor);
	sink->consume = consume;
	sink->consume_context = consume_context;
	sink->initialized = true;
	return 0;
}

static inline void
ub320i_ts_sink_reset(struct ub320i_ts_sink *sink)
{
	if (!sink || !sink->initialized)
		return;

	ub320i_ts_monitor_reset(&sink->monitor);
	memset(&sink->stats, 0, sizeof(sink->stats));
	sink->last_parse_error = 0;
}

static inline void
ub320i_ts_sink_destroy(struct ub320i_ts_sink *sink)
{
	if (!sink)
		return;
	memset(sink, 0, sizeof(*sink));
}

#endif /* UB320I_TS_SINK_H */
