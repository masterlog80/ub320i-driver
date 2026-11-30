/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CALLBACK_BUFFER_H
#define UB320I_CALLBACK_BUFFER_H

/*
 * Bounds-checked host/kernel helper for the recovered state-1 callback
 * buffered-result layout. This is not wired to a live stream callback.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stdint.h>
#include <string.h>
#endif

#include "ub320i_callback_recovery.h"
#include "ub320i_callback_channel.h"

/*
 * Copy the state-1 source slice, then reproduce the four byte overlays
 * observed at VA 0x17960:
 *   destination[1] = extension[+0x40C]
 *   destination[2] = extension[+0x40B]
 *   destination[3] = extension[+0x40E]
 *   destination[4] = extension[+0x40D]
 *
 * The byte count is returned separately through copied_length. The Windows
 * callback writes these four overlay bytes even when the copied slice is
 * shorter than five bytes, so destination_capacity must always be >= 5.
 *
 * Source and destination may overlap; memmove() preserves the source slice.
 * On validation failure, neither destination nor copied_length is modified.
 */
static inline int
ub320i_callback_buffered_result_copy(
        ub320i_callback_u8 *destination,
        ub320i_callback_u32 destination_capacity,
        const ub320i_callback_u8 *source,
        ub320i_callback_u32 source_capacity,
        ub320i_callback_u8 length_high,
        ub320i_callback_u8 length_low,
        ub320i_callback_u8 metadata_d,
        ub320i_callback_u8 metadata_e,
        ub320i_callback_u32 requested_length,
        ub320i_callback_u32 *copied_length)
{
        ub320i_callback_u32 length;
        ub320i_callback_u32 required_destination;

        if (!destination || !copied_length)
                return -EINVAL;

        length = ub320i_callback_buffered_result_length(
                length_high, length_low, requested_length);

        required_destination = length > 5u ? length : 5u;
        if (destination_capacity < required_destination ||
            (length && (!source || source_capacity < length)))
                return -EMSGSIZE;

        if (length)
                memmove(destination, source, length);

        destination[1] = length_low;
        destination[2] = length_high;
        destination[3] = metadata_e;
        destination[4] = metadata_d;
        *copied_length = length;
        return 0;
}

/*
 * Convenience adapter for the recovered per-channel layout. The length and
 * four overlay bytes are read from the start of channel_state->buffered:
 * +0x01/+0x02 hold the length bytes, +0x03/+0x04 the metadata bytes.
 */
static inline int
ub320i_callback_channel_buffered_result_copy(
        ub320i_callback_u8 *destination,
        ub320i_callback_u32 destination_capacity,
        const struct ub320i_callback_channel_state *channel_state,
        ub320i_callback_u32 requested_length,
        ub320i_callback_u32 *copied_length)
{
        if (!channel_state)
                return -EINVAL;

        return ub320i_callback_buffered_result_copy(
                destination, destination_capacity,
                channel_state->buffered,
                UB320I_CALLBACK_CHANNEL_BUFFER_SIZE,
                channel_state->buffered[1],
                channel_state->buffered[2],
                channel_state->buffered[3],
                channel_state->buffered[4],
                requested_length, copied_length);
}

#endif /* UB320I_CALLBACK_BUFFER_H */
