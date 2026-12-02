/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_BULK_URB_H
#define UB320I_BULK_URB_H

/*
 * Real usbcore bulk-IN transport primitives for the UB320-i.
 *
 * This adapter owns eight URBs and DMA-coherent buffers on the captured
 * bulk-IN endpoint 0x81. The nominal vendor allocation size is 0x0FA0; the
 * submitted URB length is rounded up to the endpoint's max-packet multiple
 * (4096 bytes for the captured 512-byte endpoint). It deliberately does not issue device
 * control requests 0x06/0x07, alter filter register 0x40, initialize GPIO,
 * decrypt records, or register a DVB adapter. It is not called by probe().
 *
 * Each completion copies its bytes into a per-slot staging buffer and records
 * the URB's submission sequence. A shared drain worker consumes only the next
 * expected sequence, preserving stream order if completions arrive out of
 * order. The data callback runs in workqueue/process context and may sleep,
 * but must not retain its staging buffer after returning or synchronously
 * call stop/destroy. A negative callback result stops further resubmission.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/usb.h>
#include <linux/types.h>
#include <linux/workqueue.h>

#include "ub320i_stream_queue.h"
#include "ub320i_stream_order.h"

/* Return 0 to continue streaming, or a negative errno to stop the reader. */
typedef int (*ub320i_bulk_urb_data_fn)(void *context,
                                      const u8 *data,
                                      size_t length);

/*
 * Called once in process context after a runtime reader failure. The callback
 * must schedule owner teardown elsewhere; it must not synchronously stop or
 * destroy this reader because it runs on the reader's own workqueue.
 */
typedef void (*ub320i_bulk_urb_error_fn)(void *context, int status);

struct ub320i_bulk_urb;

struct ub320i_bulk_urb_slot {
        struct ub320i_bulk_urb *owner;
        struct urb *urb;
        void *buffer;
        dma_addr_t dma;
        void *work_buffer;
        u8 index;
};

/* Diagnostic counters, updated in the completion handler under state_lock. */
struct ub320i_bulk_urb_stats {
        u64 urbs;
        u64 bytes;
        u64 empty_urbs;
        u64 errors;
        int last_error_status;
        unsigned int first_prefix_len;
        u8 first_prefix[16];
};

struct ub320i_bulk_urb_snapshot {
        struct ub320i_bulk_urb_stats stats;
        bool started;
        bool failed;
        int last_status;
};

struct ub320i_bulk_urb {
        struct usb_device *udev;
        struct usb_interface *intf;
        struct workqueue_struct *workqueue;
        struct work_struct drain_work;
        struct work_struct error_work;
        struct usb_anchor submitted;
        struct mutex lifecycle_lock;
        spinlock_t state_lock;
        struct ub320i_bulk_urb_slot slots[UB320I_STREAM_QUEUE_DEPTH];
        struct ub320i_stream_order_slot order_slots[UB320I_STREAM_QUEUE_DEPTH];
        struct ub320i_stream_order order;
        ub320i_bulk_urb_data_fn data;
        void *data_context;
        ub320i_bulk_urb_error_fn error;
        void *error_context;
        bool error_notified;
        unsigned int slot_count;
        unsigned int transfer_size;
        u8 endpoint;
        bool initialized;
        bool started;
        bool stopping;
        bool failed;
        int last_status;
        struct ub320i_bulk_urb_stats stats;
};

static inline bool
ub320i_bulk_urb_endpoint_present(struct usb_interface *intf, u8 endpoint,
                                 unsigned int *max_packet_size)
{
        struct usb_host_interface *alt;
        unsigned int i;

        if (!intf || !intf->cur_altsetting || !max_packet_size)
                return false;

        alt = intf->cur_altsetting;
        for (i = 0; i < alt->desc.bNumEndpoints; i++) {
                const struct usb_endpoint_descriptor *desc =
                        &alt->endpoint[i].desc;

                if (desc->bEndpointAddress == endpoint &&
                    usb_endpoint_is_bulk_in(desc)) {
                        *max_packet_size = usb_endpoint_maxp(desc);
                        return *max_packet_size != 0;
                }
        }
        return false;
}

static inline void
ub320i_bulk_urb_release_slots(struct ub320i_bulk_urb *stream)
{
        unsigned int i;

        for (i = 0; i < stream->slot_count; i++) {
                struct ub320i_bulk_urb_slot *slot = &stream->slots[i];

                if (slot->urb) {
                        usb_free_urb(slot->urb);
                        slot->urb = NULL;
                }
                if (slot->buffer) {
                        usb_free_coherent(stream->udev,
                                          stream->transfer_size,
                                          slot->buffer, slot->dma);
                        slot->buffer = NULL;
                        slot->dma = 0;
                }
                kfree(slot->work_buffer);
                slot->work_buffer = NULL;
                stream->order_slots[i].ready = false;
        }
}

/* Caller holds state_lock. */
static inline int
ub320i_bulk_urb_submit_locked(struct ub320i_bulk_urb *stream,
                              struct ub320i_bulk_urb_slot *slot,
                              gfp_t flags)
{
        int ret;

        if (stream->stopping || stream->failed)
                return -ESHUTDOWN;

        ub320i_stream_order_assign(&stream->order,
                                   &stream->order_slots[slot->index]);
        usb_anchor_urb(slot->urb, &stream->submitted);
        ret = usb_submit_urb(slot->urb, flags);
        if (ret) {
                usb_unanchor_urb(slot->urb);
                stream->failed = true;
                stream->last_status = ret;
        }
        return ret;
}

/*
 * Notify the owner outside completion context. The owner callback must only
 * queue teardown on a different workqueue or otherwise defer it; stopping
 * this reader synchronously here would wait for the current work item.
 */
static inline void ub320i_bulk_urb_error_worker(struct work_struct *work)
{
        struct ub320i_bulk_urb *stream =
                container_of(work, struct ub320i_bulk_urb, error_work);
        ub320i_bulk_urb_error_fn callback = NULL;
        void *context = NULL;
        unsigned long flags;
        int status = 0;

        spin_lock_irqsave(&stream->state_lock, flags);
        if (stream->failed && !stream->stopping && !stream->error_notified &&
            stream->error) {
                stream->error_notified = true;
                callback = stream->error;
                context = stream->error_context;
                status = stream->last_status;
        }
        spin_unlock_irqrestore(&stream->state_lock, flags);

        if (callback)
                callback(context, status);
}

/*
 * Drain completed URBs strictly in submission order. Completion callbacks
 * may run concurrently; a single worker consumes only the next expected
 * sequence and leaves later completions staged until their predecessors
 * arrive. The slot is not re-submitted until its data callback has returned.
 */
static inline void ub320i_bulk_urb_drain_worker(struct work_struct *work)
{
        struct ub320i_bulk_urb *stream =
                container_of(work, struct ub320i_bulk_urb, drain_work);

        for (;;) {
                struct ub320i_bulk_urb_slot *slot;
                unsigned int index;
                size_t length;
                unsigned long flags;
                int ret = 0;
                bool notify_error = false;

                spin_lock_irqsave(&stream->state_lock, flags);
                if (stream->stopping || stream->failed) {
                        stream->order.drain_scheduled = false;
                        spin_unlock_irqrestore(&stream->state_lock, flags);
                        return;
                }
                if (!ub320i_stream_order_take_next(
                            &stream->order, stream->order_slots,
                            stream->slot_count, &index, &length)) {
                        spin_unlock_irqrestore(&stream->state_lock, flags);
                        return;
                }
                slot = &stream->slots[index];
                spin_unlock_irqrestore(&stream->state_lock, flags);

                if (length && stream->data)
                        ret = stream->data(stream->data_context,
                                           slot->work_buffer, length);

                spin_lock_irqsave(&stream->state_lock, flags);
                if (ret) {
                        stream->failed = true;
                        stream->last_status = ret;
                        stream->order.drain_scheduled = false;
                        notify_error = true;
                } else if (!stream->stopping && !stream->failed) {
                        ub320i_stream_order_consumed(&stream->order);
                        ret = ub320i_bulk_urb_submit_locked(
                                stream, slot, GFP_ATOMIC);
                        if (ret) {
                                stream->order.drain_scheduled = false;
                                notify_error = true;
                        }
                } else {
                        stream->order.drain_scheduled = false;
                }
                spin_unlock_irqrestore(&stream->state_lock, flags);

                if (notify_error)
                        queue_work(stream->workqueue, &stream->error_work);
                if (ret)
                        return;
        }
}

/*
 * Completion context validates status, stages bytes in the completed slot,
 * and schedules the shared ordered drain worker. Zero-length completions
 * retain their sequence position and are re-submitted only when reached.
 */
static inline void ub320i_bulk_urb_complete(struct urb *urb)
{
        struct ub320i_bulk_urb_slot *slot = urb->context;
        struct ub320i_bulk_urb *stream = slot->owner;
        unsigned long flags;
        int ret;
        bool queue_drain = false;
        bool notify_error = false;

        usb_unanchor_urb(urb);

        if (urb->status) {
                spin_lock_irqsave(&stream->state_lock, flags);
                if (!stream->stopping) {
                        stream->stats.errors++;
                        stream->stats.last_error_status = urb->status;
                }
                if (!stream->stopping && !stream->failed) {
                        stream->failed = true;
                        stream->last_status = urb->status;
                        notify_error = true;
                }
                spin_unlock_irqrestore(&stream->state_lock, flags);
                if (notify_error)
                        queue_work(stream->workqueue, &stream->error_work);
                return;
        }

        if (urb->actual_length > stream->transfer_size) {
                spin_lock_irqsave(&stream->state_lock, flags);
                if (!stream->stopping) {
                        stream->stats.errors++;
                        stream->stats.last_error_status = -EOVERFLOW;
                }
                if (!stream->stopping && !stream->failed) {
                        stream->failed = true;
                        stream->last_status = -EOVERFLOW;
                        notify_error = true;
                }
                spin_unlock_irqrestore(&stream->state_lock, flags);
                if (notify_error)
                        queue_work(stream->workqueue, &stream->error_work);
                return;
        }

        if (urb->actual_length)
                memcpy(slot->work_buffer, urb->transfer_buffer,
                       urb->actual_length);

        spin_lock_irqsave(&stream->state_lock, flags);
        if (!stream->stopping && !stream->failed) {
                stream->stats.urbs++;
                stream->stats.bytes += urb->actual_length;
                if (!urb->actual_length)
                        stream->stats.empty_urbs++;
                if (!stream->stats.first_prefix_len &&
                    urb->actual_length >= sizeof(stream->stats.first_prefix)) {
                        memcpy(stream->stats.first_prefix, slot->work_buffer,
                               sizeof(stream->stats.first_prefix));
                        stream->stats.first_prefix_len =
                                sizeof(stream->stats.first_prefix);
                }
                ret = ub320i_stream_order_complete(
                        &stream->order, &stream->order_slots[slot->index],
                        urb->actual_length);
                if (ret < 0) {
                        stream->failed = true;
                        stream->last_status = ret;
                        notify_error = true;
                } else {
                        queue_drain = ret > 0;
                }
        }
        spin_unlock_irqrestore(&stream->state_lock, flags);

        if (notify_error)
                queue_work(stream->workqueue, &stream->error_work);
        if (queue_drain)
                queue_work(stream->workqueue, &stream->drain_work);
}

/*
 * Initialize metadata only; no URB allocation, endpoint submission or device
 * control request occurs here. The endpoint must be present as bulk-IN in the
 * interface's current alternate setting.
 */
static inline int
ub320i_bulk_urb_init(struct ub320i_bulk_urb *stream,
                     struct usb_interface *intf,
                     u8 endpoint,
                     ub320i_bulk_urb_data_fn data,
                     void *data_context)
{
        unsigned int i;
        unsigned int max_packet_size = 0;
        size_t rounded_transfer_size;

        if (!stream || !intf || !data || endpoint != 0x81 ||
            !ub320i_bulk_urb_endpoint_present(intf, endpoint,
                                             &max_packet_size))
                return -EINVAL;

        rounded_transfer_size = ub320i_stream_transfer_size_round_up(
                UB320I_STREAM_TRANSFER_SIZE, max_packet_size);
        if (!rounded_transfer_size ||
            rounded_transfer_size > (size_t)(~0U))
                return -EOVERFLOW;

        memset(stream, 0, sizeof(*stream));
        stream->udev = usb_get_dev(interface_to_usbdev(intf));
        stream->workqueue = alloc_ordered_workqueue("ub320i_bulk_urb", 0);
        if (!stream->workqueue) {
                usb_put_dev(stream->udev);
                stream->udev = NULL;
                return -ENOMEM;
        }
        stream->intf = intf;
        stream->endpoint = endpoint;
        stream->slot_count = UB320I_STREAM_QUEUE_DEPTH;
        stream->transfer_size = (unsigned int)rounded_transfer_size;
        stream->data = data;
        stream->data_context = data_context;
        for (i = 0; i < stream->slot_count; i++) {
                struct ub320i_bulk_urb_slot *slot = &stream->slots[i];

                slot->owner = stream;
                slot->index = (u8)i;
        }
        ub320i_stream_order_init(&stream->order);
        INIT_WORK(&stream->drain_work, ub320i_bulk_urb_drain_worker);
        INIT_WORK(&stream->error_work, ub320i_bulk_urb_error_worker);
        init_usb_anchor(&stream->submitted);
        mutex_init(&stream->lifecycle_lock);
        spin_lock_init(&stream->state_lock);
        stream->initialized = true;
        return 0;
}

/*
 * Install an optional asynchronous error notification before starting the
 * reader. The callback runs on the reader workqueue and must defer teardown.
 */
static inline int
ub320i_bulk_urb_set_error_handler(struct ub320i_bulk_urb *stream,
                                  ub320i_bulk_urb_error_fn error,
                                  void *error_context)
{
        unsigned long flags;
        int ret = 0;

        if (!stream || !stream->initialized)
                return -EINVAL;

        mutex_lock(&stream->lifecycle_lock);
        spin_lock_irqsave(&stream->state_lock, flags);
        if (stream->started)
                ret = -EBUSY;
        else {
                stream->error = error;
                stream->error_context = error_context;
        }
        spin_unlock_irqrestore(&stream->state_lock, flags);
        mutex_unlock(&stream->lifecycle_lock);
        return ret;
}

/*
 * Allocate every URB and coherent buffer before submitting any transfer.
 * Initial submission is all-or-cleanup: on failure, kill all submitted URBs
 * synchronously and release every allocated slot. This does not start the
 * device-side stream; KWorld request 0x06 and filter-run sequencing remain
 * the responsibility of a later, separately reviewed integration.
 */
static inline int
ub320i_bulk_urb_start_reader(struct ub320i_bulk_urb *stream)
{
        unsigned int i;
        unsigned long flags;
        int ret = 0;

        if (!stream || !stream->initialized)
                return -EINVAL;

        mutex_lock(&stream->lifecycle_lock);
        if (stream->started) {
                ret = -EBUSY;
                goto out_unlock;
        }

        spin_lock_irqsave(&stream->state_lock, flags);
        stream->stopping = false;
        stream->failed = false;
        stream->error_notified = false;
        stream->last_status = 0;
        memset(&stream->stats, 0, sizeof(stream->stats));
        ub320i_stream_order_init(&stream->order);
        spin_unlock_irqrestore(&stream->state_lock, flags);

        for (i = 0; i < stream->slot_count; i++) {
                struct ub320i_bulk_urb_slot *slot = &stream->slots[i];

                slot->urb = usb_alloc_urb(0, GFP_KERNEL);
                if (!slot->urb) {
                        ret = -ENOMEM;
                        goto rollback;
                }

                slot->buffer = usb_alloc_coherent(
                        stream->udev, stream->transfer_size, GFP_KERNEL,
                        &slot->dma);
                if (!slot->buffer) {
                        ret = -ENOMEM;
                        goto rollback;
                }

                slot->work_buffer = kmalloc(stream->transfer_size,
                                            GFP_KERNEL);
                if (!slot->work_buffer) {
                        ret = -ENOMEM;
                        goto rollback;
                }

                usb_fill_bulk_urb(slot->urb, stream->udev,
                                  usb_rcvbulkpipe(stream->udev,
                                                  stream->endpoint & USB_ENDPOINT_NUMBER_MASK),
                                  slot->buffer, stream->transfer_size,
                                  ub320i_bulk_urb_complete, slot);
                slot->urb->transfer_dma = slot->dma;
                slot->urb->transfer_flags |= URB_NO_TRANSFER_DMA_MAP;
        }

        stream->started = true;
        for (i = 0; i < stream->slot_count; i++) {
                spin_lock_irqsave(&stream->state_lock, flags);
                ret = ub320i_bulk_urb_submit_locked(
                        stream, &stream->slots[i], GFP_ATOMIC);
                spin_unlock_irqrestore(&stream->state_lock, flags);
                if (ret)
                        goto rollback;
        }
        goto out_unlock;

rollback:
        spin_lock_irqsave(&stream->state_lock, flags);
        stream->stopping = true;
        spin_unlock_irqrestore(&stream->state_lock, flags);
        for (i = 0; i < stream->slot_count; i++) {
                if (stream->slots[i].urb)
                        usb_kill_urb(stream->slots[i].urb);
        }
        cancel_work_sync(&stream->drain_work);
        cancel_work_sync(&stream->error_work);
        ub320i_bulk_urb_release_slots(stream);
        stream->started = false;
out_unlock:
        mutex_unlock(&stream->lifecycle_lock);
        return ret;
}

/* Consistent copy of the diagnostic counters and state flags. */
static inline void
ub320i_bulk_urb_stats_snapshot(struct ub320i_bulk_urb *stream,
                               struct ub320i_bulk_urb_snapshot *out)
{
        unsigned long flags;

        memset(out, 0, sizeof(*out));
        if (!stream || !stream->initialized)
                return;

        spin_lock_irqsave(&stream->state_lock, flags);
        out->stats = stream->stats;
        out->started = stream->started;
        out->failed = stream->failed;
        out->last_status = stream->last_status;
        spin_unlock_irqrestore(&stream->state_lock, flags);
}

/* Stop re-arming first, then synchronously quiesce every submitted URB. */
static inline int
ub320i_bulk_urb_stop_reader(struct ub320i_bulk_urb *stream)
{
        unsigned long flags;

        if (!stream || !stream->initialized)
                return -EINVAL;

        mutex_lock(&stream->lifecycle_lock);
        spin_lock_irqsave(&stream->state_lock, flags);
        stream->stopping = true;
        spin_unlock_irqrestore(&stream->state_lock, flags);

        {
                unsigned int i;

                for (i = 0; i < stream->slot_count; i++) {
                        if (stream->slots[i].urb)
                                usb_kill_urb(stream->slots[i].urb);
                }
                cancel_work_sync(&stream->drain_work);
                cancel_work_sync(&stream->error_work);
        }
        ub320i_bulk_urb_release_slots(stream);
        stream->started = false;
        mutex_unlock(&stream->lifecycle_lock);
        return 0;
}

/* Final release; caller must have stopped the reader before device teardown. */
static inline void
ub320i_bulk_urb_destroy(struct ub320i_bulk_urb *stream)
{
        if (!stream || !stream->initialized)
                return;

        ub320i_bulk_urb_stop_reader(stream);
        destroy_workqueue(stream->workqueue);
        stream->workqueue = NULL;
        usb_put_dev(stream->udev);
        stream->udev = NULL;
        stream->intf = NULL;
        stream->initialized = false;
}

#endif /* __KERNEL__ */

#endif /* UB320I_BULK_URB_H */
