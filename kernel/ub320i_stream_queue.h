/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_QUEUE_H
#define UB320I_STREAM_QUEUE_H

/*
 * Host-testable model of the UB320-i bulk-reader resource lifecycle.
 *
 * Static KWorld analysis shows eight bulk transfer contexts with a nominal
 * 0xFA0-byte (4000-byte) allocation input. The Windows bulk-URB builder rounds
 * that length up to a multiple of the endpoint maximum packet size before
 * submission. For captured endpoint 0x81 (512-byte max packet), this produces
 * a 4096-byte transfer buffer. The reader is prepared before device request
 * 0x06; request 0x07 precedes reader-resource cleanup during teardown.
 *
 * This header deliberately does not allocate kernel URBs or perform USB I/O.
 * It is a deterministic lifecycle model for tests and API review only. A
 * future usbcore adapter must provide its own locking/completion discipline,
 * DMA-coherent buffer rules, usb_anchor/usb_kill_urb handling and disconnect
 * synchronization. Do not call these helpers from a live completion path.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_queue_u8;
typedef u16 ub320i_queue_u16;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_queue_u8;
typedef uint16_t ub320i_queue_u16;
#endif

#define UB320I_STREAM_QUEUE_DEPTH          8u
/* Nominal vendor buffer size before endpoint-maxpacket rounding. */
#define UB320I_STREAM_TRANSFER_SIZE        0x0fa0u

/*
 * Match the Windows bulk-URB builder: round a nominal transfer length up to
 * the next maximum-packet-size multiple. Zero means invalid input or overflow.
 */
static inline size_t
ub320i_stream_transfer_size_round_up(size_t transfer_size,
                                     size_t max_packet_size)
{
        size_t packets;

        if (!transfer_size || !max_packet_size)
                return 0;

        packets = transfer_size / max_packet_size;
        if (transfer_size % max_packet_size)
                packets++;
        if (packets > (size_t)-1 / max_packet_size)
                return 0;

        return packets * max_packet_size;
}

enum ub320i_stream_queue_state {
        UB320I_STREAM_QUEUE_IDLE = 0,
        UB320I_STREAM_QUEUE_PREPARING,
        UB320I_STREAM_QUEUE_RUNNING,
        UB320I_STREAM_QUEUE_FAILED,
        UB320I_STREAM_QUEUE_STOPPING,
        UB320I_STREAM_QUEUE_STOPPED,
};

struct ub320i_stream_queue_ops {
        int (*allocate)(void *context, ub320i_queue_u8 slot,
                        ub320i_queue_u16 transfer_size);
        int (*submit)(void *context, ub320i_queue_u8 slot);
        void (*kill)(void *context, ub320i_queue_u8 slot);
        void (*release)(void *context, ub320i_queue_u8 slot);
};

struct ub320i_stream_queue_slot {
        ub320i_queue_u8 allocated;
        ub320i_queue_u8 in_flight;
};

struct ub320i_stream_queue {
        const struct ub320i_stream_queue_ops *ops;
        void *context;
        struct ub320i_stream_queue_slot slots[UB320I_STREAM_QUEUE_DEPTH];
        ub320i_queue_u8 slot_count;
        ub320i_queue_u16 transfer_size;
        enum ub320i_stream_queue_state state;
};

static inline void
ub320i_stream_queue_init(struct ub320i_stream_queue *queue)
{
        if (queue)
                memset(queue, 0, sizeof(*queue));
}

/*
 * Release every allocated slot in reverse order. The caller must first ensure
 * that no slot remains in flight; this is enforced by rollback/stop below.
 */
static inline void
ub320i_stream_queue_release_allocated(struct ub320i_stream_queue *queue)
{
        unsigned int i;

        for (i = queue->slot_count; i > 0; i--) {
                unsigned int slot = i - 1u;

                if (queue->slots[slot].allocated) {
                        queue->ops->release(queue->context,
                                             (ub320i_queue_u8)slot);
                        queue->slots[slot].allocated = 0;
                }
        }
}

/* Synchronously cancel all submitted slots, then release their resources. */
static inline void
ub320i_stream_queue_rollback(struct ub320i_stream_queue *queue)
{
        unsigned int i;

        queue->state = UB320I_STREAM_QUEUE_STOPPING;
        for (i = queue->slot_count; i > 0; i--) {
                unsigned int slot = i - 1u;

                if (queue->slots[slot].in_flight) {
                        queue->ops->kill(queue->context,
                                         (ub320i_queue_u8)slot);
                        queue->slots[slot].in_flight = 0;
                }
        }

        ub320i_stream_queue_release_allocated(queue);
        queue->state = UB320I_STREAM_QUEUE_FAILED;
}

/*
 * Allocate all transfer resources and submit the initial set of reads.
 * This models the captured host-reader preparation that precedes request
 * 0x06. It does not issue request 0x06 or change filter register 0x40.
 *
 * The ops are synchronous orchestration callbacks. The test/model caller
 * serializes calls; this is not a concurrency-safe replacement for a real
 * URB completion implementation.
 */
static inline int
ub320i_stream_queue_prepare(
        struct ub320i_stream_queue *queue,
        const struct ub320i_stream_queue_ops *ops,
        void *context,
        ub320i_queue_u8 slot_count,
        ub320i_queue_u16 transfer_size)
{
        unsigned int i;
        int ret;

        if (!queue || !ops || !ops->allocate || !ops->submit ||
            !ops->kill || !ops->release ||
            slot_count == 0 || slot_count > UB320I_STREAM_QUEUE_DEPTH ||
            transfer_size == 0)
                return -EINVAL;

        if (queue->state != UB320I_STREAM_QUEUE_IDLE &&
            queue->state != UB320I_STREAM_QUEUE_STOPPED)
                return -EBUSY;

        memset(queue->slots, 0, sizeof(queue->slots));
        queue->ops = ops;
        queue->context = context;
        queue->slot_count = slot_count;
        queue->transfer_size = transfer_size;
        queue->state = UB320I_STREAM_QUEUE_PREPARING;

        for (i = 0; i < slot_count; i++) {
                ret = ops->allocate(context, (ub320i_queue_u8)i,
                                    transfer_size);
                if (ret) {
                        ub320i_stream_queue_rollback(queue);
                        return ret;
                }
                queue->slots[i].allocated = 1;
        }

        for (i = 0; i < slot_count; i++) {
                ret = ops->submit(context, (ub320i_queue_u8)i);
                if (ret) {
                        ub320i_stream_queue_rollback(queue);
                        return ret;
                }
                queue->slots[i].in_flight = 1;
        }

        queue->state = UB320I_STREAM_QUEUE_RUNNING;
        return 0;
}

/*
 * Mark one completed slot and immediately re-submit it while the queue is
 * running. A failed re-submit transitions to FAILED; the owner must schedule
 * teardown outside the completion callback. No automatic retry is invented.
 */
static inline int
ub320i_stream_queue_resubmit_completed(struct ub320i_stream_queue *queue,
                                       ub320i_queue_u8 slot)
{
        int ret;

        if (!queue || !queue->ops || slot >= queue->slot_count)
                return -EINVAL;
        if (!queue->slots[slot].allocated ||
            !queue->slots[slot].in_flight)
                return -EINVAL;

        queue->slots[slot].in_flight = 0;
        if (queue->state != UB320I_STREAM_QUEUE_RUNNING)
                return -ESHUTDOWN;

        ret = queue->ops->submit(queue->context, slot);
        if (ret) {
                queue->state = UB320I_STREAM_QUEUE_FAILED;
                return ret;
        }

        queue->slots[slot].in_flight = 1;
        return 0;
}

/*
 * Stop any active or failed queue. The owner must send the device-side 0x07
 * command before calling this helper, matching the reconstructed KWorld
 * teardown sequence. kill() must synchronously wait for a slot to quiesce.
 */
static inline int
ub320i_stream_queue_stop(struct ub320i_stream_queue *queue)
{
        if (!queue)
                return -EINVAL;
        if (queue->state == UB320I_STREAM_QUEUE_IDLE ||
            queue->state == UB320I_STREAM_QUEUE_STOPPED)
                return 0;
        if (!queue->ops)
                return -EINVAL;

        queue->state = UB320I_STREAM_QUEUE_STOPPING;
        {
                unsigned int i;

                for (i = queue->slot_count; i > 0; i--) {
                        unsigned int slot = i - 1u;

                        if (queue->slots[slot].in_flight) {
                                queue->ops->kill(queue->context,
                                                 (ub320i_queue_u8)slot);
                                queue->slots[slot].in_flight = 0;
                        }
                }
        }

        ub320i_stream_queue_release_allocated(queue);
        queue->state = UB320I_STREAM_QUEUE_STOPPED;
        return 0;
}

#endif /* UB320I_STREAM_QUEUE_H */
