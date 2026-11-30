/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_ORDER_H
#define UB320I_STREAM_ORDER_H

/*
 * Submission-order bookkeeping for concurrently completed bulk URBs.
 *
 * The caller serializes every operation (the kernel adapter uses its state
 * spinlock). A slot receives its sequence when submitted, not when its
 * completion callback happens. The drain worker may consume only the next
 * expected sequence, even if later URBs complete first.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u64 ub320i_order_u64;
#else
#include <stdbool.h>
#include <stddef.h>
#include <errno.h>
#include <stdint.h>
typedef uint64_t ub320i_order_u64;
#endif

struct ub320i_stream_order_slot {
        ub320i_order_u64 sequence;
        size_t length;
        bool ready;
};

struct ub320i_stream_order {
        ub320i_order_u64 next_submit;
        ub320i_order_u64 next_consume;
        bool drain_scheduled;
};

static inline void
ub320i_stream_order_init(struct ub320i_stream_order *order)
{
        if (!order)
                return;
        order->next_submit = 0;
        order->next_consume = 0;
        order->drain_scheduled = false;
}

/* Called immediately before usb_submit_urb(), under the caller's lock. */
static inline void
ub320i_stream_order_assign(struct ub320i_stream_order *order,
                           struct ub320i_stream_order_slot *slot)
{
        slot->sequence = order->next_submit++;
        slot->length = 0;
        slot->ready = false;
}

/*
 * Mark a submitted slot complete. Returns 1 when the caller must queue the
 * drain worker, 0 when a worker is already scheduled, or a negative errno.
 */
static inline int
ub320i_stream_order_complete(struct ub320i_stream_order *order,
                             struct ub320i_stream_order_slot *slot,
                             size_t length)
{
        if (!order || !slot)
                return -EINVAL;
        if (slot->ready)
                return -EALREADY;

        slot->length = length;
        slot->ready = true;
        if (order->drain_scheduled)
                return 0;

        order->drain_scheduled = true;
        return 1;
}

/*
 * Claim only the next sequence for consumption. If it is not ready, clear
 * drain_scheduled atomically with the readiness check; a later completion
 * will then schedule another worker. The caller invokes consumed() only
 * after the downstream callback has finished successfully.
 */
static inline bool
ub320i_stream_order_take_next(struct ub320i_stream_order *order,
                              struct ub320i_stream_order_slot *slots,
                              unsigned int slot_count,
                              unsigned int *slot_index,
                              size_t *length)
{
        unsigned int i;

        if (!order || !slots || !slot_index || !length)
                return false;

        for (i = 0; i < slot_count; i++) {
                if (slots[i].ready &&
                    slots[i].sequence == order->next_consume) {
                        slots[i].ready = false;
                        *slot_index = i;
                        *length = slots[i].length;
                        return true;
                }
        }

        order->drain_scheduled = false;
        return false;
}

static inline void
ub320i_stream_order_consumed(struct ub320i_stream_order *order)
{
        if (order)
                order->next_consume++;
}

#endif /* UB320I_STREAM_ORDER_H */
