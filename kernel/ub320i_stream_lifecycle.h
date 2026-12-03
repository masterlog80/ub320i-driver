/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_LIFECYCLE_H
#define UB320I_STREAM_LIFECYCLE_H

/*
 * Mockable coordinator for the captured UB320-i stream activation order.
 *
 * The owner supplies operations for channel-zero filter preparation,
 * session-parameter initialization, reader start, channel start, filter-run
 * enable, channel stop and reader stop.
 * This header performs no USB I/O and is not called from probe/startup.
 * The caller must complete GPIO/secondary startup, tuner/demodulator
 * initialization before invoking start(); PID-table programming remains
 * unresolved and is not represented. This coordinator models the capture's
 * channel-zero filter preparation -> 0x13 -> reader/channel/run-bit sequence,
 * plus the optional post-start 0x13=0xFFFF arming, but not those other
 * prerequisites or unexplained shutdown 0x13=0x00FF.
 *
 * The reader-start callback must be all-or-nothing: on error it must leave no
 * submitted URBs or allocated reader resources behind. Stop callbacks must be
 * synchronous with respect to their resources. Any failed start leaves the
 * coordinator FAILED, even if host cleanup succeeds: earlier control writes
 * may have partially changed device state, and no reset sequence is proven.
 * The owner must perform an independently verified device reset before
 * reinitializing the coordinator. The owner must serialize start() and stop();
 * this coordinator deliberately contains no internal lock.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stdbool.h>
#endif

struct ub320i_stream_lifecycle_ops {
	int (*initialize_parameters)(void *context);
	int (*prepare_filter)(void *context);
	/* Optional captured type-0x11 request 0x12, conditional on failed capability. */
	int (*pre_parameter_control)(void *context);
	int (*start_reader)(void *context);
	int (*start_channel)(void *context);
	int (*enable_filter_run)(void *context, bool enabled);
	/* Optional captured post-start 0x13 0xFFFF arming; see ub320i_startup.h. */
	int (*arm_stream)(void *context);
	int (*stop_channel)(void *context);
	int (*stop_reader)(void *context);
};

enum ub320i_stream_lifecycle_state {
	UB320I_STREAM_LIFECYCLE_IDLE = 0,
	UB320I_STREAM_LIFECYCLE_RUNNING,
	UB320I_STREAM_LIFECYCLE_STOPPED,
	UB320I_STREAM_LIFECYCLE_FAILED,
};

struct ub320i_stream_lifecycle {
	const struct ub320i_stream_lifecycle_ops *ops;
	void *context;
	enum ub320i_stream_lifecycle_state state;
	bool reader_started;
	/* May be active once start was attempted; clear only after stop succeeds. */
	bool channel_started;
	/* A failed start may leave untracked device state even after host rollback. */
	bool start_failed;
	int last_start_error;
	int last_cleanup_error;
};

static inline int
ub320i_stream_lifecycle_init(
		struct ub320i_stream_lifecycle *lifecycle,
		const struct ub320i_stream_lifecycle_ops *ops,
		void *context)
{
	if (!lifecycle || !ops || !ops->initialize_parameters ||
	    !ops->prepare_filter || !ops->start_reader || !ops->start_channel ||
	    !ops->enable_filter_run || !ops->stop_channel ||
	    !ops->stop_reader)
		return -EINVAL;

	lifecycle->ops = ops;
	lifecycle->context = context;
	lifecycle->state = UB320I_STREAM_LIFECYCLE_IDLE;
	lifecycle->reader_started = false;
	lifecycle->channel_started = false;
	lifecycle->start_failed = false;
	lifecycle->last_start_error = 0;
	lifecycle->last_cleanup_error = 0;
	return 0;
}

static inline int
ub320i_stream_lifecycle_stop(struct ub320i_stream_lifecycle *lifecycle);

/*
 * Start in the captured order:
 *   channel-zero filter preparation (0x09, 0x40 TS-input RMW, 0x41/0x43,
 *   opaque 0x0A) -> optional opaque 0x12 -> session-derived 0x13 parameters
 *   -> host reader ->
 *   request 0x06 -> filter register 0x40 run bit.
 *
 * On a post-reader failure, unwind acquired resources and any device
 * operation whose control transfer may have taken effect despite an error.
 * If cleanup itself fails, retain the corresponding ownership flag so a
 * later stop() call can retry cleanup; start() will refuse to reuse the owner.
 */
static inline int
ub320i_stream_lifecycle_start(struct ub320i_stream_lifecycle *lifecycle)
{
	int ret;

	if (!lifecycle || !lifecycle->ops)
		return -EINVAL;
	if (lifecycle->state == UB320I_STREAM_LIFECYCLE_RUNNING ||
	    lifecycle->reader_started || lifecycle->channel_started)
		return -EBUSY;
	/*
	 * Earlier initialization callbacks may have changed device state before
	 * returning an error. There is no proven reset/rollback for those writes;
	 * require the owner to reset the device and initialize a fresh lifecycle.
	 */
	if (lifecycle->start_failed)
		return -EUCLEAN;

	lifecycle->last_start_error = 0;
	lifecycle->last_cleanup_error = 0;

	/*
	 * The USB capture places filter reset/input setup, the 0x41/0x43
	 * writes and opaque 0x0A query before the 20 session-derived 0x13
	 * writes. The conditional opaque 0x12 call, when enabled by the caller
	 * after a failed type-0x11 capability probe, belongs between these stages.
	 */
	ret = lifecycle->ops->prepare_filter(lifecycle->context);
	if (ret)
		goto start_failed;

	if (lifecycle->ops->pre_parameter_control) {
		ret = lifecycle->ops->pre_parameter_control(lifecycle->context);
		if (ret)
			goto start_failed;
	}

	ret = lifecycle->ops->initialize_parameters(lifecycle->context);
	if (ret)
		goto start_failed;

	ret = lifecycle->ops->start_reader(lifecycle->context);
	if (ret)
		goto start_failed;
	lifecycle->reader_started = true;

	/*
	 * A failed control transfer does not prove that the device rejected the
	 * command: it may have acted before the host observed a timeout or short
	 * response. Track the channel as potentially active before issuing start,
	 * so rollback always attempts the captured stop command.
	 */
	lifecycle->channel_started = true;
	ret = lifecycle->ops->start_channel(lifecycle->context);
	if (ret)
		goto rollback;

	ret = lifecycle->ops->enable_filter_run(lifecycle->context, true);
	if (ret)
		goto rollback;

	/*
	 * The capture follows the run-bit write with three 0x13 0xFFFF requests;
	 * without them no bulk data was ever observed on hardware.
	 */
	if (lifecycle->ops->arm_stream) {
		ret = lifecycle->ops->arm_stream(lifecycle->context);
		if (ret)
			goto rollback;
	}

	lifecycle->state = UB320I_STREAM_LIFECYCLE_RUNNING;
	return 0;

rollback:
	lifecycle->last_start_error = ret;
	/* Preserve the failed-attempt latch even if resource cleanup succeeds. */
	lifecycle->start_failed = true;
	lifecycle->state = UB320I_STREAM_LIFECYCLE_FAILED;
	(void)ub320i_stream_lifecycle_stop(lifecycle);
	return ret;

start_failed:
	lifecycle->last_start_error = ret;
	lifecycle->start_failed = true;
	lifecycle->state = UB320I_STREAM_LIFECYCLE_FAILED;
	return ret;
}

/*
 * Stop the device-side channel before synchronously stopping/freeing the
 * host reader. Both cleanup operations are attempted even when the first
 * fails. Filter-run disable is deliberately not guessed here; its shutdown
 * semantics are not established by the current capture.
 */
static inline int
ub320i_stream_lifecycle_stop(struct ub320i_stream_lifecycle *lifecycle)
{
	int first_error = 0;
	int ret;

	if (!lifecycle || !lifecycle->ops)
		return -EINVAL;

	lifecycle->last_cleanup_error = 0;

	if (lifecycle->channel_started) {
		ret = lifecycle->ops->stop_channel(lifecycle->context);
		if (!ret)
			lifecycle->channel_started = false;
		else
			first_error = ret;
	}

	if (lifecycle->reader_started) {
		ret = lifecycle->ops->stop_reader(lifecycle->context);
		if (!ret)
			lifecycle->reader_started = false;
		else if (!first_error)
			first_error = ret;
	}

	lifecycle->last_cleanup_error = first_error;
	if (lifecycle->channel_started || lifecycle->reader_started ||
	    lifecycle->start_failed)
		lifecycle->state = UB320I_STREAM_LIFECYCLE_FAILED;
	else
		lifecycle->state = UB320I_STREAM_LIFECYCLE_STOPPED;
	return first_error;
}


/*
 * The USB interface has disappeared: device-side stop commands can no longer
 * be relied upon. The stream-device owner must first quiesce host URBs, then
 * use this terminal transition to discard channel ownership without sending
 * another control request to a disconnected device.
 */
static inline void
ub320i_stream_lifecycle_mark_disconnected(
                struct ub320i_stream_lifecycle *lifecycle)
{
        if (!lifecycle || !lifecycle->ops)
                return;

        lifecycle->reader_started = false;
        lifecycle->channel_started = false;
        lifecycle->start_failed = false;
        lifecycle->last_cleanup_error = 0;
        lifecycle->state = UB320I_STREAM_LIFECYCLE_STOPPED;
}

#endif /* UB320I_STREAM_LIFECYCLE_H */
