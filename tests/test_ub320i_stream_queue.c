/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_stream_queue.h"

#define EVENT_CAPACITY 128u

enum event_type {
        EVENT_ALLOCATE = 1,
        EVENT_SUBMIT,
        EVENT_KILL,
        EVENT_RELEASE,
};

struct event {
        enum event_type type;
        ub320i_queue_u8 slot;
        ub320i_queue_u16 transfer_size;
};

struct mock_queue {
        struct event events[EVENT_CAPACITY];
        unsigned int event_count;
        int fail_allocate_slot;
        int fail_submit_slot;
        unsigned int fail_submit_count;
};

static void record_event(struct mock_queue *mock, enum event_type type,
                         ub320i_queue_u8 slot,
                         ub320i_queue_u16 transfer_size)
{
        assert(mock != NULL);
        assert(mock->event_count < EVENT_CAPACITY);
        mock->events[mock->event_count].type = type;
        mock->events[mock->event_count].slot = slot;
        mock->events[mock->event_count].transfer_size = transfer_size;
        mock->event_count++;
}

static int mock_allocate(void *context, ub320i_queue_u8 slot,
                         ub320i_queue_u16 transfer_size)
{
        struct mock_queue *mock = context;

        record_event(mock, EVENT_ALLOCATE, slot, transfer_size);
        if (mock->fail_allocate_slot == (int)slot)
                return -ENOMEM;
        return 0;
}

static int mock_submit(void *context, ub320i_queue_u8 slot)
{
        struct mock_queue *mock = context;

        record_event(mock, EVENT_SUBMIT, slot, 0);
        if (mock->fail_submit_slot == (int)slot &&
            mock->fail_submit_count) {
                mock->fail_submit_count--;
                return -EIO;
        }
        return 0;
}

static void mock_kill(void *context, ub320i_queue_u8 slot)
{
        record_event(context, EVENT_KILL, slot, 0);
}

static void mock_release(void *context, ub320i_queue_u8 slot)
{
        record_event(context, EVENT_RELEASE, slot, 0);
}

static const struct ub320i_stream_queue_ops mock_ops = {
        .allocate = mock_allocate,
        .submit = mock_submit,
        .kill = mock_kill,
        .release = mock_release,
};

static void assert_event(const struct mock_queue *mock, unsigned int index,
                         enum event_type type, unsigned int slot)
{
        assert(index < mock->event_count);
        assert(mock->events[index].type == type);
        assert(mock->events[index].slot == slot);
}

static void test_captured_queue_shape_and_start_order(void)
{
        struct ub320i_stream_queue queue;
        struct mock_queue mock = {
                .fail_allocate_slot = -1,
                .fail_submit_slot = -1,
        };
        unsigned int i;

        ub320i_stream_queue_init(&queue);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock,
                       UB320I_STREAM_QUEUE_DEPTH,
                       UB320I_STREAM_TRANSFER_SIZE) == 0);

        assert(queue.state == UB320I_STREAM_QUEUE_RUNNING);
        assert(queue.slot_count == 8);
        assert(queue.transfer_size == 0x0fa0);
        assert(mock.event_count == 16);

        /* All eight resources are allocated before the first submit. */
        for (i = 0; i < 8; i++) {
                assert_event(&mock, i, EVENT_ALLOCATE, i);
                assert(mock.events[i].transfer_size == 0x0fa0);
        }
        for (i = 0; i < 8; i++)
                assert_event(&mock, 8u + i, EVENT_SUBMIT, i);

        for (i = 0; i < 8; i++) {
                assert(queue.slots[i].allocated);
                assert(queue.slots[i].in_flight);
        }

        /* A completion resubmits exactly that slot while RUNNING. */
        assert(ub320i_stream_queue_resubmit_completed(&queue, 3) == 0);
        assert(mock.event_count == 17);
        assert_event(&mock, 16, EVENT_SUBMIT, 3);
        assert(queue.slots[3].in_flight);

        /* Stop kills pending slots in reverse order, then releases them. */
        assert(ub320i_stream_queue_stop(&queue) == 0);
        assert(queue.state == UB320I_STREAM_QUEUE_STOPPED);
        assert(mock.event_count == 33);
        for (i = 0; i < 8; i++)
                assert_event(&mock, 17u + i, EVENT_KILL, 7u - i);
        for (i = 0; i < 8; i++)
                assert_event(&mock, 25u + i, EVENT_RELEASE, 7u - i);

        for (i = 0; i < 8; i++) {
                assert(!queue.slots[i].allocated);
                assert(!queue.slots[i].in_flight);
        }

        /* A stopped queue does not re-submit, and stop is idempotent. */
        assert(ub320i_stream_queue_resubmit_completed(&queue, 3) == -EINVAL);
        assert(ub320i_stream_queue_stop(&queue) == 0);
        assert(mock.event_count == 33);
}

static void test_partial_allocation_rolls_back_without_submit(void)
{
        struct ub320i_stream_queue queue;
        struct mock_queue mock = {
                .fail_allocate_slot = 3,
                .fail_submit_slot = -1,
        };
        unsigned int i;

        ub320i_stream_queue_init(&queue);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 8, 0x0fa0) == -ENOMEM);
        assert(queue.state == UB320I_STREAM_QUEUE_FAILED);

        /* Four allocation attempts; three successful resources released. */
        assert(mock.event_count == 7);
        for (i = 0; i < 4; i++)
                assert_event(&mock, i, EVENT_ALLOCATE, i);
        assert_event(&mock, 4, EVENT_RELEASE, 2);
        assert_event(&mock, 5, EVENT_RELEASE, 1);
        assert_event(&mock, 6, EVENT_RELEASE, 0);
}

static void test_initial_submit_failure_cancels_and_frees_all(void)
{
        struct ub320i_stream_queue queue;
        struct mock_queue mock = {
                .fail_allocate_slot = -1,
                .fail_submit_slot = 4,
                .fail_submit_count = 1,
        };
        unsigned int i;

        ub320i_stream_queue_init(&queue);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 8, 0x0fa0) == -EIO);
        assert(queue.state == UB320I_STREAM_QUEUE_FAILED);

        /* Eight allocations, submits 0..4, kills 3..0, releases 7..0. */
        assert(mock.event_count == 8u + 5u + 4u + 8u);
        for (i = 0; i < 8; i++)
                assert_event(&mock, i, EVENT_ALLOCATE, i);
        for (i = 0; i < 5; i++)
                assert_event(&mock, 8u + i, EVENT_SUBMIT, i);
        for (i = 0; i < 4; i++)
                assert_event(&mock, 13u + i, EVENT_KILL, 3u - i);
        for (i = 0; i < 8; i++)
                assert_event(&mock, 17u + i, EVENT_RELEASE, 7u - i);
}

static void test_completion_resubmit_failure_requires_stop(void)
{
        struct ub320i_stream_queue queue;
        struct mock_queue mock = {
                .fail_allocate_slot = -1,
                .fail_submit_slot = 2,
                .fail_submit_count = 0,
        };
        unsigned int i;

        ub320i_stream_queue_init(&queue);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 4, 0x0fa0) == 0);
        assert(queue.state == UB320I_STREAM_QUEUE_RUNNING);

        /* Arm the slot-specific failure only for the completion re-submit. */
        mock.fail_submit_count = 1;
        assert(ub320i_stream_queue_resubmit_completed(&queue, 2) == -EIO);
        assert(queue.state == UB320I_STREAM_QUEUE_FAILED);
        assert(!queue.slots[2].in_flight);

        /* Other completion callbacks must not restart a failed queue. */
        assert(ub320i_stream_queue_resubmit_completed(&queue, 1) ==
               -ESHUTDOWN);
        assert(!queue.slots[1].in_flight);

        assert(ub320i_stream_queue_stop(&queue) == 0);
        assert(queue.state == UB320I_STREAM_QUEUE_STOPPED);

        /* Slot 2 failed its re-submit; slot 1 completed while failed.
         * Only slots 3 and 0 remain in flight and are killed.
         */
        assert(mock.event_count == 15);
        assert_event(&mock, 9, EVENT_KILL, 3);
        assert_event(&mock, 10, EVENT_KILL, 0);
        for (i = 0; i < 4; i++)
                assert_event(&mock, 11u + i, EVENT_RELEASE, 3u - i);
}

static void test_validation_and_restart_after_stop(void)
{
        struct ub320i_stream_queue queue;
        struct mock_queue mock = {
                .fail_allocate_slot = -1,
                .fail_submit_slot = -1,
        };

        ub320i_stream_queue_init(&queue);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 0, 0x0fa0) == -EINVAL);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 9, 0x0fa0) == -EINVAL);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 8, 0) == -EINVAL);
        assert(mock.event_count == 0);

        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 2, 0x0fa0) == 0);
        assert(ub320i_stream_queue_stop(&queue) == 0);
        assert(ub320i_stream_queue_prepare(
                       &queue, &mock_ops, &mock, 2, 0x0fa0) == 0);
        assert(queue.state == UB320I_STREAM_QUEUE_RUNNING);
        assert(ub320i_stream_queue_stop(&queue) == 0);
}


static void test_bulk_transfer_size_rounding(void)
{
        /* 4000 bytes rounded to the captured 512-byte endpoint maxpacket. */
        assert(UB320I_STREAM_TRANSFER_SIZE == 0x0fa0u);
        assert(ub320i_stream_transfer_size_round_up(
                       UB320I_STREAM_TRANSFER_SIZE, 512) == 4096);

        /* Other packet sizes use the same generic rounding rule. */
        assert(ub320i_stream_transfer_size_round_up(4000, 64) == 4032);
        assert(ub320i_stream_transfer_size_round_up(4096, 512) == 4096);
        assert(ub320i_stream_transfer_size_round_up((size_t)-1, 512) == 0);

        assert(ub320i_stream_transfer_size_round_up(0, 512) == 0);
        assert(ub320i_stream_transfer_size_round_up(4000, 0) == 0);
}

int main(void)
{
        test_captured_queue_shape_and_start_order();
        test_partial_allocation_rolls_back_without_submit();
        test_initial_submit_failure_cancels_and_frees_all();
        test_completion_resubmit_failure_requires_stop();
        test_validation_and_restart_after_stop();
        test_bulk_transfer_size_rounding();

        puts("UB320-i bulk queue lifecycle tests: PASS");
        return 0;
}
