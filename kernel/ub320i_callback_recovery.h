/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CALLBACK_RECOVERY_H
#define UB320I_CALLBACK_RECOVERY_H

/*
 * Pure decision logic for the callback-driven Windows recovery branch.
 *
 * This models only the branch conditions reconstructed from the archived
 * x64 driver. It performs no USB I/O, buffer copies, locking, reader teardown,
 * bridge snapshot restoration, or stream restart.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_callback_u8;
typedef u32 ub320i_callback_u32;
#else
#include <errno.h>
#include <stdint.h>
typedef uint8_t ub320i_callback_u8;
typedef uint32_t ub320i_callback_u32;
#endif

enum ub320i_callback_action {
        UB320I_CALLBACK_RETURN = 0,
        UB320I_CALLBACK_DELIVER_BUFFER,
        UB320I_CALLBACK_QUERY_PREDICATE,
        UB320I_CALLBACK_RESTART_CHANNEL,
};

/*
 * State-1 buffered result length from per-channel bytes +0x40B/+0x40C.
 * The high byte contributes only its low nibble. The vendor adds three
 * framing/metadata bytes, then caps the result at 0xB7 and the caller's
 * requested length. This computes a length only; it does not copy data.
 */
#define UB320I_CALLBACK_BUFFERED_RESULT_MAX 0x00b7u
static inline ub320i_callback_u32
ub320i_callback_buffered_result_length(ub320i_callback_u8 length_high,
                                       ub320i_callback_u8 length_low,
                                       ub320i_callback_u32 requested_length)
{
        ub320i_callback_u32 length =
                (((ub320i_callback_u32)length_high & 0x0fu) << 8) |
                (ub320i_callback_u32)length_low;

        length += 3u;
        if (length > UB320I_CALLBACK_BUFFERED_RESULT_MAX)
                length = UB320I_CALLBACK_BUFFERED_RESULT_MAX;
        if (length > requested_length)
                length = requested_length;
        return length;
}

/*
 * Helper VA 0x1AEDC returns true only when its one-byte request-0x02 read
 * succeeds and both masked bits are set. The bit meanings are unknown.
 */
#define UB320I_CALLBACK_PREDICATE_MASK 0x0au
static inline ub320i_callback_u8
ub320i_callback_predicate_from_read(int read_succeeded,
                                     ub320i_callback_u8 raw_value)
{
        return read_succeeded &&
               (raw_value & UB320I_CALLBACK_PREDICATE_MASK) ==
               UB320I_CALLBACK_PREDICATE_MASK;
}

struct ub320i_callback_recovery_input {
        ub320i_callback_u32 state;
        ub320i_callback_u8 active_marker;
        ub320i_callback_u8 channel;
        ub320i_callback_u8 predicate_known;
        ub320i_callback_u8 predicate_value;
        ub320i_callback_u8 buffered_length_high; /* extension +0x40B */
        ub320i_callback_u8 buffered_length_low;  /* extension +0x40C */
        ub320i_callback_u8 buffer_metadata_d;    /* extension +0x40D */
        ub320i_callback_u8 buffer_metadata_e;    /* extension +0x40E */
        ub320i_callback_u32 requested_length;
        ub320i_callback_u32 producer_counter;
        ub320i_callback_u32 consumer_counter;
};

struct ub320i_callback_recovery_result {
        enum ub320i_callback_action action;
        ub320i_callback_u32 next_state;
        ub320i_callback_u8 deliver_buffer;
        ub320i_callback_u8 restart_required;
        ub320i_callback_u8 consumer_counter_updated;
        ub320i_callback_u32 next_consumer_counter;
        ub320i_callback_u32 buffered_length;
        /* Bytes overlaid at caller-buffer offsets +1, +2, +3, +4. */
        ub320i_callback_u8 buffer_overlay[4];
};

/*
 * The callback has three meaningful paths:
 *
 * - State 1: deliver buffered bytes, then perform the common active-channel
 *   check.
 * - State 2 with equal counters: return state 2 immediately.
 * - State 2 with changed counters: update the consumer counter and run the
 *   channel-zero predicate. A true predicate returns state 2; false changes
 *   the state to 4 and performs the common active-channel check. The original
 *   helper returns false for nonzero channels without issuing the read.
 * - Other states: perform the common active-channel check.
 *
 * Common handling restarts only when active_marker == 1.
 *
 * For channel zero, callers must set predicate_known only after the original
 * request-0x02 retry helper has completed. A failed read is represented by a
 * known false predicate, matching the recovered helper's boolean result.
 */
static inline int
ub320i_callback_recovery_decide(
        const struct ub320i_callback_recovery_input *input,
        struct ub320i_callback_recovery_result *result)
{
        ub320i_callback_u32 state;
        int common_active_path = 0;

        if (!input || !result || input->channel > 1u ||
            input->active_marker > 1u ||
            input->predicate_known > 1u ||
            input->predicate_value > 1u)
                return -EINVAL;

        state = input->state;
        result->action = UB320I_CALLBACK_RETURN;
        result->next_state = state;
        result->deliver_buffer = 0;
        result->restart_required = 0;
        result->consumer_counter_updated = 0;
        result->next_consumer_counter = input->consumer_counter;
        result->buffered_length = 0;
        result->buffer_overlay[0] = 0;
        result->buffer_overlay[1] = 0;
        result->buffer_overlay[2] = 0;
        result->buffer_overlay[3] = 0;

        if (state == 1u) {
                result->buffered_length =
                        ub320i_callback_buffered_result_length(
                                input->buffered_length_high,
                                input->buffered_length_low,
                                input->requested_length);
                result->buffer_overlay[0] = input->buffered_length_low;
                result->buffer_overlay[1] = input->buffered_length_high;
                result->buffer_overlay[2] = input->buffer_metadata_e;
                result->buffer_overlay[3] = input->buffer_metadata_d;
                result->deliver_buffer = 1;
                common_active_path = 1;
                result->action = UB320I_CALLBACK_DELIVER_BUFFER;
        } else if (state == 2u) {
                if (input->producer_counter ==
                    input->consumer_counter)
                        return 0;

                result->consumer_counter_updated = 1;
                result->next_consumer_counter =
                        input->producer_counter;

                if (input->channel == 0u && !input->predicate_known) {
                        result->action =
                                UB320I_CALLBACK_QUERY_PREDICATE;
                        return 0;
                }

                if (input->channel == 0u &&
                    input->predicate_value) {
                        result->next_state = 2u;
                        return 0;
                }

                result->next_state = 4u;
                state = 4u;
                common_active_path = 1;
        } else {
                common_active_path = 1;
        }

        if (common_active_path && input->active_marker == 1u) {
                result->restart_required = 1;
                if (!result->deliver_buffer)
                        result->action = UB320I_CALLBACK_RESTART_CHANNEL;
        }

        return 0;
}

#endif /* UB320I_CALLBACK_RECOVERY_H */
