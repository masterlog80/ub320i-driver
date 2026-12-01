/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TUNE_DEBUG_H
#define UB320I_TUNE_DEBUG_H
/*
 * Opt-in diagnostic: program one channel from the recovered 56-entry table
 * and poll the recovered EE:32 lock predicate. Nothing else is touched: no
 * session/request 0x13, no filter or channel start (0x06/0x07), no URBs, no
 * DVB registration. The only writes are the vendor tuner register writes
 * (0xC0:05/06/07 behind the 0xEE:02 gate) and the final EE:01=02 apply.
 *
 * "Locked" here only means the vendor predicate (EE:32 & 0x0A) == 0x0A. The
 * individual bit meanings are unknown. Not locking is a finding, not an
 * error: the helper returns 0 and reports locked=false. Any failed transfer
 * stops immediately and is returned; nothing is retried beyond the transport
 * layer's own bounded policy, and no rollback is attempted (the tuner
 * registers are simply overwritten by the next tune or by re-enumeration).
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#endif
#include "ub320i_frontend_status.h"
#include "ub320i_tuner.h"

#define UB320I_TUNE_DEBUG_FIRST_CHANNEL 13u
#define UB320I_TUNE_DEBUG_LAST_CHANNEL  68u
#define UB320I_TUNE_DEBUG_BASE_KHZ      473000u
#define UB320I_TUNE_DEBUG_STEP_KHZ      6000u
#define UB320I_TUNE_DEBUG_MAX_POLLS     20u
#define UB320I_TUNE_DEBUG_POLL_MS       100u
#define UB320I_TUNE_DEBUG_LOCK_MASK     0x0au

struct ub320i_tune_debug_result {
	unsigned int channel;
	unsigned int frequency_khz;
	int tune_error;
	int read_error;
	unsigned int polls;
	ub320i_frontend_u8 raw_status;
	bool raw_valid;
	bool locked;
	bool valid;
};

/*
 * Parse a plain decimal UHF channel number (13..68), tolerating trailing
 * whitespace/newline. Anything else is rejected before any USB traffic.
 */
static inline int
ub320i_tune_debug_parse_channel(const char *buf, size_t count,
				unsigned int *channel)
{
	unsigned int value = 0;
	unsigned int digits = 0;
	size_t i = 0;

	if (!buf || !channel)
		return -EINVAL;

	while (i < count && buf[i] >= '0' && buf[i] <= '9') {
		value = value * 10u + (unsigned int)(buf[i] - '0');
		digits++;
		i++;
		if (digits > 3u)
			return -EINVAL;
	}
	if (!digits)
		return -EINVAL;
	while (i < count) {
		if (buf[i] != '\n' && buf[i] != ' ' && buf[i] != '\t' &&
		    buf[i] != '\r' && buf[i] != '\0')
			return -EINVAL;
		i++;
	}
	if (value < UB320I_TUNE_DEBUG_FIRST_CHANNEL ||
	    value > UB320I_TUNE_DEBUG_LAST_CHANNEL)
		return -ERANGE;

	*channel = value;
	return 0;
}

static inline unsigned int
ub320i_tune_debug_channel_khz(unsigned int channel)
{
	return UB320I_TUNE_DEBUG_BASE_KHZ +
	       UB320I_TUNE_DEBUG_STEP_KHZ *
	       (channel - UB320I_TUNE_DEBUG_FIRST_CHANNEL);
}

static inline int
ub320i_transport_tune_debug(const struct ub320i_transport_io *io,
			    unsigned int channel, unsigned int max_polls,
			    unsigned int poll_ms,
			    struct ub320i_tune_debug_result *result)
{
	ub320i_tuner_u8 selected = 0;
	ub320i_frontend_u8 raw = 0;
	unsigned int i;
	int ret;

	if (!io || !io->control_in || !io->delay_ms || !result)
		return -EINVAL;
	if (channel < UB320I_TUNE_DEBUG_FIRST_CHANNEL ||
	    channel > UB320I_TUNE_DEBUG_LAST_CHANNEL)
		return -ERANGE;
	if (!max_polls || max_polls > UB320I_TUNE_DEBUG_MAX_POLLS)
		return -EINVAL;

	result->channel = channel;
	result->frequency_khz = ub320i_tune_debug_channel_khz(channel);
	result->tune_error = 0;
	result->read_error = 0;
	result->polls = 0;
	result->raw_status = 0;
	result->raw_valid = false;
	result->locked = false;
	result->valid = false;

	ret = ub320i_transport_tuner_set_frequency(io, result->frequency_khz,
						   &selected);
	if (!ret && selected != (ub320i_tuner_u8)channel)
		ret = -EPROTO; /* table disagreed with the channel number */
	if (ret) {
		result->tune_error = ret;
		result->valid = true;
		return ret;
	}

	for (i = 0; i < max_polls; i++) {
		if (i)
			io->delay_ms(io->context, poll_ms);
		ret = ub320i_transport_i2c_read_retry(
			io, UB320I_FRONTEND_STATUS_ADDRESS,
			UB320I_FRONTEND_STATUS_LOCK_REGISTER, 0, &raw, 1);
		result->polls = i + 1u;
		if (ret) {
			result->read_error = ret;
			result->valid = true;
			return ret;
		}
		result->raw_status = raw;
		result->raw_valid = true;
		if ((raw & UB320I_TUNE_DEBUG_LOCK_MASK) ==
		    UB320I_TUNE_DEBUG_LOCK_MASK) {
			result->locked = true;
			break;
		}
	}

	result->valid = true;
	return 0;
}

#endif /* UB320I_TUNE_DEBUG_H */
