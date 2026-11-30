/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CALLBACK_HANDLER_H
#define UB320I_CALLBACK_HANDLER_H

/*
 * Mockable orchestration of the reconstructed Windows callback state paths.
 *
 * The owner must serialize access to channel_state (the Windows callback
 * holds the per-channel lock). All I/O and reader lifecycle work is delegated
 * to injected helpers. This header is not called from a live stream callback.
 */
#include "ub320i_callback_buffer.h"
#include "ub320i_callback_channel.h"
#include "ub320i_callback_executor.h"
#include "ub320i_callback_predicate.h"

struct ub320i_callback_handler_result {
        ub320i_callback_channel_u32 next_state;
        ub320i_callback_channel_u32 copied_length;
        ub320i_callback_channel_u8 predicate_queried;
        ub320i_callback_channel_u8 predicate_value;
        ub320i_callback_channel_u8 recovery_attempted;
        ub320i_callback_channel_u8 recovery_completed;
};

static inline int
ub320i_callback_handler_validate_executor(
        const struct ub320i_callback_executor *executor,
        ub320i_callback_channel_u8 channel)
{
        if (!executor || !executor->ops ||
            executor->channel != channel || !executor->reader_owned ||
            executor->state != UB320I_CALLBACK_EXECUTOR_IDLE)
                return -EINVAL;
        return 0;
}

/*
 * Handle one callback-state evaluation:
 * - state 1: copy the bounded buffered result and overlay its four header
 *   bytes, then run common active-channel recovery if the marker is set;
 * - state 2: return immediately when counters match; otherwise update the
 *   consumer counter and evaluate the channel-zero predicate (channel one is
 *   false without a read). A true predicate returns state 2; false sets state
 *   4 and enters common active-channel recovery;
 * - all other states: enter common active-channel recovery.
 *
 * If recovery is needed, executor callbacks must synchronously stop/release
 * the old reader, reset/restore, allocate/start the new reader/channel, and
 * clear the device-level +0x688 and per-channel active markers on success.
 *
 * The caller supplies the separate filter mode, snapshot-validity result,
 * and destination buffer. snapshot_valid may be 1 only after the complete
 * 65-byte per-channel image was captured successfully. State-1 buffer copying
 * occurs before any requested recovery, matching the Windows callback order.
 * On a recovery error, copied_length remains valid and state/counter changes
 * already made by the callback are preserved.
 */
static inline int
ub320i_callback_handle(
        struct ub320i_callback_channel_state *channel_state,
        ub320i_callback_channel_u8 channel,
        ub320i_callback_channel_u32 requested_length,
        ub320i_callback_channel_u8 *destination,
        ub320i_callback_channel_u32 destination_capacity,
        ub320i_callback_channel_u32 *copied_length,
        const struct ub320i_transport_io *io,
        struct ub320i_callback_executor *executor,
        ub320i_callback_channel_u8 filter_mode,
        ub320i_callback_channel_u8 snapshot_valid,
        struct ub320i_callback_handler_result *result)
{
        ub320i_callback_channel_u32 state;
        ub320i_callback_channel_u8 predicate = 0;
        int common_active_path = 0;
        int ret;

        if (!channel_state || !result ||
            channel >= UB320I_CALLBACK_CHANNEL_COUNT ||
            snapshot_valid > 1u)
                return -EINVAL;

        result->next_state = channel_state->state;
        result->copied_length = 0;
        result->predicate_queried = 0;
        result->predicate_value = 0;
        result->recovery_attempted = 0;
        result->recovery_completed = 0;
        state = channel_state->state;

        if (state == 1u) {
                ret = ub320i_callback_buffered_result_copy(
                        destination, destination_capacity,
                        channel_state->buffered,
                        UB320I_CALLBACK_CHANNEL_BUFFER_SIZE,
                        channel_state->buffered[1],
                        channel_state->buffered[2],
                        channel_state->buffered[3],
                        channel_state->buffered[4],
                        requested_length, copied_length);
                if (ret)
                        return ret;
                result->copied_length = *copied_length;
                common_active_path = 1;
        } else if (state == 2u) {
                if (channel_state->producer_counter ==
                    channel_state->consumer_counter)
                        return 0;

                if (channel == 0u && (!io || !io->control_in ||
                                      !io->delay_ms))
                        return -EINVAL;

                channel_state->consumer_counter =
                        channel_state->producer_counter;

                if (channel == 0u) {
                        predicate = ub320i_transport_callback_predicate(io,
                                                                        channel);
                        result->predicate_queried = 1;
                        result->predicate_value = predicate;
                }

                if (predicate) {
                        result->next_state = 2u;
                        return 0;
                }

                channel_state->state = 4u;
                result->next_state = 4u;
                common_active_path = 1;
        } else {
                common_active_path = 1;
        }

        if (common_active_path && channel_state->active_marker == 1u) {
                ret = ub320i_callback_handler_validate_executor(executor,
                                                                channel);
                if (ret)
                        return ret;

                if (!snapshot_valid)
                        return -ENODATA;

                result->recovery_attempted = 1;
                ret = ub320i_callback_executor_run(
                        executor, filter_mode, channel_state->snapshot,
                        UB320I_CALLBACK_CHANNEL_SNAPSHOT_SIZE,
                        snapshot_valid);
                if (ret)
                        return ret;

                channel_state->active_marker = 0;
                result->recovery_completed = 1;
        }

        result->next_state = channel_state->state;
        return 0;
}

#endif /* UB320I_CALLBACK_HANDLER_H */
