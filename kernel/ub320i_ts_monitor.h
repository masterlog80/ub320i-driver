/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TS_MONITOR_H
#define UB320I_TS_MONITOR_H

/*
 * Stateful, side-effect-free MPEG-TS accounting.
 *
 * This helper assumes the caller has already established that each 188-byte
 * input is an MPEG-TS packet. It tracks payload continuity per PID and
 * reports repeated continuity counters as ambiguous: without retaining and
 * comparing the full previous packet it cannot distinguish a legal duplicate
 * packet from a continuity error. It performs no DVB or USB operations.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
#include <linux/string.h>
typedef u8 ub320i_tsmon_u8;
typedef u16 ub320i_tsmon_u16;
typedef u64 ub320i_tsmon_u64;
#else
#include <errno.h>
#include <stdint.h>
typedef uint8_t ub320i_tsmon_u8;
typedef uint16_t ub320i_tsmon_u16;
typedef uint64_t ub320i_tsmon_u64;
#endif

#include "ub320i_ts_packet.h"

#define UB320I_TS_PID_COUNT 8192u

#define UB320I_TS_EVENT_CONTINUITY_GAP  0x01u
#define UB320I_TS_EVENT_REPEATED_CC     0x02u
#define UB320I_TS_EVENT_DISCONTINUITY   0x04u
#define UB320I_TS_EVENT_TRANSPORT_ERROR 0x08u
#define UB320I_TS_EVENT_SCRAMBLED       0x10u

struct ub320i_ts_pid_state {
	ub320i_tsmon_u8 last_payload_cc;
	ub320i_tsmon_u8 have_payload_cc;
};

struct ub320i_ts_monitor_stats {
	ub320i_tsmon_u64 packets;
	ub320i_tsmon_u64 payload_packets;
	ub320i_tsmon_u64 adaptation_only_packets;
	ub320i_tsmon_u64 transport_error_packets;
	ub320i_tsmon_u64 scrambled_packets;
	ub320i_tsmon_u64 continuity_gaps;
	ub320i_tsmon_u64 repeated_continuity;
	ub320i_tsmon_u64 explicit_discontinuities;
};

struct ub320i_ts_monitor {
	struct ub320i_ts_pid_state pid[UB320I_TS_PID_COUNT];
	struct ub320i_ts_monitor_stats stats;
};

/*
 * Parse and account for one packet. The optional event output is assigned
 * only on success. A repeated CC is deliberately not called a duplicate:
 * that requires byte-for-byte comparison with the previous payload packet.
 */
static inline int
ub320i_ts_monitor_push(struct ub320i_ts_monitor *monitor,
		      const ub320i_tsmon_u8 *packet, size_t length,
		      ub320i_tsmon_u8 *events)
{
	struct ub320i_ts_packet_info info;
	struct ub320i_ts_pid_state *state;
	ub320i_tsmon_u8 found = 0;
	int ret;

	if (!monitor || !packet)
		return -EINVAL;

	ret = ub320i_ts_packet_parse(packet, length, &info);
	if (ret)
		return ret;

	monitor->stats.packets++;
	if (info.transport_error_indicator) {
		monitor->stats.transport_error_packets++;
		found |= UB320I_TS_EVENT_TRANSPORT_ERROR;
	}
	if (info.scrambling_control) {
		monitor->stats.scrambled_packets++;
		found |= UB320I_TS_EVENT_SCRAMBLED;
	}
	if (info.pid != UB320I_TS_NULL_PID) {
		state = &monitor->pid[info.pid];
		if (info.discontinuity_indicator) {
			state->have_payload_cc = 0;
			monitor->stats.explicit_discontinuities++;
			found |= UB320I_TS_EVENT_DISCONTINUITY;
		}

		if (info.has_payload) {
			monitor->stats.payload_packets++;
			if (state->have_payload_cc) {
				ub320i_tsmon_u8 expected =
					(state->last_payload_cc + 1u) & 0x0fu;

				if (info.continuity_counter ==
				    state->last_payload_cc) {
					monitor->stats.repeated_continuity++;
					found |= UB320I_TS_EVENT_REPEATED_CC;
				} else if (info.continuity_counter != expected) {
					monitor->stats.continuity_gaps++;
					found |= UB320I_TS_EVENT_CONTINUITY_GAP;
				}
			}
			state->last_payload_cc = info.continuity_counter;
			state->have_payload_cc = 1;
		} else {
			monitor->stats.adaptation_only_packets++;
		}
	} else if (!info.has_payload) {
		monitor->stats.adaptation_only_packets++;
	}

	if (events)
		*events = found;
	return 0;
}

static inline void
ub320i_ts_monitor_reset(struct ub320i_ts_monitor *monitor)
{
	if (!monitor)
		return;
#ifdef __KERNEL__
	memset(monitor, 0, sizeof(*monitor));
#else
	{
		unsigned char *p = (unsigned char *)monitor;
		size_t i;

		for (i = 0; i < sizeof(*monitor); i++)
			p[i] = 0;
	}
#endif
}

#endif /* UB320I_TS_MONITOR_H */
