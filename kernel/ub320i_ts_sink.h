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
typedef u16 ub320i_tssink_u16;
typedef u64 ub320i_tssink_u64;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t ub320i_tssink_u8;
typedef uint16_t ub320i_tssink_u16;
typedef uint64_t ub320i_tssink_u64;
#endif

#include "ub320i_ts_monitor.h"

typedef void (*ub320i_ts_sink_record_fn)(
		void *context,
		const ub320i_tssink_u8 record[UB320I_TS_PACKET_SIZE]);

/*
 * Diagnostics kept with the counters: why packets were rejected, the first
 * rejected packet and the first accepted packets as raw (already transformed)
 * prefixes, and a small PID histogram of accepted packets. Counting only.
 */
#define UB320I_TS_SINK_SAMPLE_BYTES 24u
#define UB320I_TS_SINK_SAMPLES      4u
#define UB320I_TS_SINK_TOP_PIDS     16u

struct ub320i_ts_sink_pid_count {
	ub320i_tssink_u16 pid;
	ub320i_tssink_u64 count;
};

struct ub320i_ts_sink_stats {
	ub320i_tssink_u64 received;
	ub320i_tssink_u64 accepted;
	ub320i_tssink_u64 rejected;
	ub320i_tssink_u64 consumer_calls;
	ub320i_tssink_u64 rejected_bad_message;	/* -EBADMSG */
	ub320i_tssink_u64 rejected_protocol;	/* -EPROTO (afc == 0) */
	ub320i_tssink_u64 rejected_other;
	ub320i_tssink_u8 first_rejected_valid;
	ub320i_tssink_u8 first_rejected[UB320I_TS_SINK_SAMPLE_BYTES];
	unsigned int accepted_samples;
	ub320i_tssink_u8 accepted_sample[UB320I_TS_SINK_SAMPLES]
					[UB320I_TS_SINK_SAMPLE_BYTES];
	unsigned int pid_used;
	struct ub320i_ts_sink_pid_count pid[UB320I_TS_SINK_TOP_PIDS];
	ub320i_tssink_u64 pid_overflow;	/* accepted, PID table already full */
};

struct ub320i_ts_sink {
	struct ub320i_ts_monitor monitor;
	struct ub320i_ts_sink_stats stats;
	ub320i_ts_sink_record_fn consume;
	void *consume_context;
	int last_parse_error;
	bool initialized;
};

static inline void
ub320i_ts_sink_note_accepted(struct ub320i_ts_sink_stats *stats,
			     const ub320i_tssink_u8 record[UB320I_TS_PACKET_SIZE])
{
	ub320i_tssink_u16 pid = (ub320i_tssink_u16)
		(((ub320i_tssink_u16)(record[1] & 0x1fu) << 8) | record[2]);
	unsigned int i;

	if (stats->accepted_samples < UB320I_TS_SINK_SAMPLES) {
		memcpy(stats->accepted_sample[stats->accepted_samples], record,
		       UB320I_TS_SINK_SAMPLE_BYTES);
		stats->accepted_samples++;
	}

	for (i = 0; i < stats->pid_used; i++) {
		if (stats->pid[i].pid == pid) {
			stats->pid[i].count++;
			return;
		}
	}
	if (stats->pid_used < UB320I_TS_SINK_TOP_PIDS) {
		stats->pid[stats->pid_used].pid = pid;
		stats->pid[stats->pid_used].count = 1;
		stats->pid_used++;
		return;
	}
	stats->pid_overflow++;
}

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
		if (ret == -EBADMSG)
			sink->stats.rejected_bad_message++;
		else if (ret == -EPROTO)
			sink->stats.rejected_protocol++;
		else
			sink->stats.rejected_other++;
		if (!sink->stats.first_rejected_valid) {
			memcpy(sink->stats.first_rejected, record,
			       UB320I_TS_SINK_SAMPLE_BYTES);
			sink->stats.first_rejected_valid = 1;
		}
		sink->last_parse_error = ret;
		return;
	}

	sink->stats.accepted++;
	ub320i_ts_sink_note_accepted(&sink->stats, record);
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
