/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>

#include "../kernel/ub320i_stream_order.h"

#define SLOT_COUNT 4u
#define EXHAUSTIVE_SLOT_COUNT 8u

static void test_out_of_order_completions_are_drained_in_submit_order(void)
{
        struct ub320i_stream_order order;
        struct ub320i_stream_order_slot slots[SLOT_COUNT] = { 0 };
        unsigned int index;
        size_t length;
        unsigned int i;

        ub320i_stream_order_init(&order);
        for (i = 0; i < SLOT_COUNT; i++)
                ub320i_stream_order_assign(&order, &slots[i]);

        /* Later transfers finish first. Only the first completion queues work. */
        assert(ub320i_stream_order_complete(&order, &slots[2], 300) == 1);
        assert(ub320i_stream_order_complete(&order, &slots[3], 400) == 0);
        assert(ub320i_stream_order_complete(&order, &slots[1], 200) == 0);
        assert(order.drain_scheduled);

        /* A drain pass cannot skip missing sequence zero. */
        assert(!ub320i_stream_order_take_next(
                &order, slots, SLOT_COUNT, &index, &length));
        assert(!order.drain_scheduled);

        /* Sequence zero arrives later and schedules a fresh drain pass. */
        assert(ub320i_stream_order_complete(&order, &slots[0], 100) == 1);
        for (i = 0; i < SLOT_COUNT; i++) {
                assert(ub320i_stream_order_take_next(
                        &order, slots, SLOT_COUNT, &index, &length));
                assert(index == i);
                assert(length == (size_t)(i + 1u) * 100u);
                ub320i_stream_order_consumed(&order);
        }
        assert(order.next_consume == SLOT_COUNT);
        assert(!ub320i_stream_order_take_next(
                &order, slots, SLOT_COUNT, &index, &length));
        assert(!order.drain_scheduled);
}

static void test_empty_completion_keeps_its_sequence_position(void)
{
        struct ub320i_stream_order order;
        struct ub320i_stream_order_slot slots[2] = { 0 };
        unsigned int index;
        size_t length;

        ub320i_stream_order_init(&order);
        ub320i_stream_order_assign(&order, &slots[0]);
        ub320i_stream_order_assign(&order, &slots[1]);

        assert(ub320i_stream_order_complete(&order, &slots[1], 188) == 1);
        assert(ub320i_stream_order_complete(&order, &slots[0], 0) == 0);
        assert(ub320i_stream_order_take_next(
                &order, slots, 2, &index, &length));
        assert(index == 0);
        assert(length == 0);
        ub320i_stream_order_consumed(&order);
        assert(ub320i_stream_order_take_next(
                &order, slots, 2, &index, &length));
        assert(index == 1);
        assert(length == 188);
        ub320i_stream_order_consumed(&order);
}

static void test_duplicate_completion_is_rejected(void)
{
        struct ub320i_stream_order order;
        struct ub320i_stream_order_slot slot = { 0 };

        ub320i_stream_order_init(&order);
        ub320i_stream_order_assign(&order, &slot);
        assert(ub320i_stream_order_complete(&order, &slot, 12) == 1);
        assert(ub320i_stream_order_complete(&order, &slot, 12) == -EALREADY);
}

static void test_slot_reuse_gets_a_new_sequence(void)
{
        struct ub320i_stream_order order;
        struct ub320i_stream_order_slot slots[2] = { 0 };
        unsigned int index;
        size_t length;

        ub320i_stream_order_init(&order);
        ub320i_stream_order_assign(&order, &slots[0]);
        ub320i_stream_order_assign(&order, &slots[1]);
        assert(ub320i_stream_order_complete(&order, &slots[0], 10) == 1);
        assert(ub320i_stream_order_take_next(&order, slots, 2,
                                             &index, &length));
        assert(index == 0 && length == 10);
        ub320i_stream_order_consumed(&order);
        assert(!ub320i_stream_order_take_next(&order, slots, 2,
                                              &index, &length));

        ub320i_stream_order_assign(&order, &slots[0]);
        assert(slots[0].sequence == 2);
        assert(ub320i_stream_order_complete(&order, &slots[1], 0) == 1);
        assert(ub320i_stream_order_complete(&order, &slots[0], 30) == 0);
        assert(ub320i_stream_order_take_next(&order, slots, 2,
                                             &index, &length));
        assert(index == 1 && length == 0);
        ub320i_stream_order_consumed(&order);
        assert(ub320i_stream_order_take_next(&order, slots, 2,
                                             &index, &length));
        assert(index == 0 && length == 30);
        ub320i_stream_order_consumed(&order);
}

/*
 * Exhaust all 8! completion permutations. This validates the order tracker
 * independently of scheduler timing: every slot is assigned in submission
 * order, completions arrive in an arbitrary permutation, and consumption
 * must still produce exactly the original sequence.
 */
static unsigned int exhaustive_permutations;

static void check_completion_permutation(const unsigned int completion_order[
                                                  EXHAUSTIVE_SLOT_COUNT])
{
        struct ub320i_stream_order order;
        struct ub320i_stream_order_slot slots[EXHAUSTIVE_SLOT_COUNT] = { 0 };
        unsigned int index;
        size_t length;
        unsigned int i;

        ub320i_stream_order_init(&order);
        for (i = 0; i < EXHAUSTIVE_SLOT_COUNT; i++)
                ub320i_stream_order_assign(&order, &slots[i]);

        for (i = 0; i < EXHAUSTIVE_SLOT_COUNT; i++) {
                unsigned int slot = completion_order[i];
                int expected = i == 0 ? 1 : 0;

                assert(ub320i_stream_order_complete(
                               &order, &slots[slot],
                               (size_t)(slot + 1u) * 188u) == expected);
        }

        for (i = 0; i < EXHAUSTIVE_SLOT_COUNT; i++) {
                assert(ub320i_stream_order_take_next(
                        &order, slots, EXHAUSTIVE_SLOT_COUNT,
                        &index, &length));
                assert(index == i);
                assert(length == (size_t)(i + 1u) * 188u);
                ub320i_stream_order_consumed(&order);
        }

        assert(order.next_consume == EXHAUSTIVE_SLOT_COUNT);
        assert(!ub320i_stream_order_take_next(
                &order, slots, EXHAUSTIVE_SLOT_COUNT, &index, &length));
        assert(!order.drain_scheduled);
        exhaustive_permutations++;
}

static void enumerate_completion_permutations(
        unsigned int depth,
        unsigned int order[EXHAUSTIVE_SLOT_COUNT],
        bool used[EXHAUSTIVE_SLOT_COUNT])
{
        unsigned int i;

        if (depth == EXHAUSTIVE_SLOT_COUNT) {
                check_completion_permutation(order);
                return;
        }

        for (i = 0; i < EXHAUSTIVE_SLOT_COUNT; i++) {
                if (used[i])
                        continue;
                used[i] = true;
                order[depth] = i;
                enumerate_completion_permutations(depth + 1u, order, used);
                used[i] = false;
        }
}

static void test_all_eight_slot_completion_permutations(void)
{
        unsigned int order[EXHAUSTIVE_SLOT_COUNT] = { 0 };
        bool used[EXHAUSTIVE_SLOT_COUNT] = { false };

        exhaustive_permutations = 0;
        enumerate_completion_permutations(0, order, used);
        assert(exhaustive_permutations == 40320u);
}

int main(void)
{
        test_out_of_order_completions_are_drained_in_submit_order();
        test_empty_completion_keeps_its_sequence_position();
        test_duplicate_completion_is_rejected();
        test_slot_reuse_gets_a_new_sequence();
        test_all_eight_slot_completion_permutations();
        puts("UB320-i stream completion ordering tests: PASS (40320 permutations)");
        return 0;
}
