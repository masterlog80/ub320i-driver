/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_callback_recovery.h"

static struct ub320i_callback_recovery_input input_base(void)
{
        struct ub320i_callback_recovery_input input;

        memset(&input, 0, sizeof(input));
        input.state = 0;
        input.channel = 0;
        return input;
}

static void test_buffered_result_length_formula_and_caps(void)
{
        assert(ub320i_callback_buffered_result_length(0x00, 0x00, 1000) == 3);
        assert(ub320i_callback_buffered_result_length(0x00, 0x01, 1000) == 4);
        assert(ub320i_callback_buffered_result_length(0x00, 0x64, 1000) == 103);
        assert(ub320i_callback_buffered_result_length(0x00, 0xff, 1000) ==
               UB320I_CALLBACK_BUFFERED_RESULT_MAX);
        assert(ub320i_callback_buffered_result_length(0x01, 0x00, 1000) ==
               UB320I_CALLBACK_BUFFERED_RESULT_MAX);
        assert(ub320i_callback_buffered_result_length(0x0f, 0xff, 1000) ==
               UB320I_CALLBACK_BUFFERED_RESULT_MAX);
        /* Only the low nibble of the high byte contributes. */
        assert(ub320i_callback_buffered_result_length(0xf0, 0x01, 1000) == 4);
        /* The caller's requested length is an independent upper bound. */
        assert(ub320i_callback_buffered_result_length(0x00, 0x64, 7) == 7);
        assert(ub320i_callback_buffered_result_length(0x00, 0xff, 0) == 0);
}

static void test_channel_zero_predicate_requires_success_and_both_bits(void)
{
        assert(ub320i_callback_predicate_from_read(1, 0x0a) == 1);
        assert(ub320i_callback_predicate_from_read(1, 0x0b) == 1);
        assert(ub320i_callback_predicate_from_read(1, 0x08) == 0);
        assert(ub320i_callback_predicate_from_read(1, 0x02) == 0);
        assert(ub320i_callback_predicate_from_read(1, 0x00) == 0);
        /* A failed read is false even if stale/raw bits match. */
        assert(ub320i_callback_predicate_from_read(0, 0x0a) == 0);
}

static void test_state_one_buffer_length_and_overlay_order(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 1;
        input.requested_length = 64;
        input.buffered_length_high = 0x00;
        input.buffered_length_low = 0x20;
        input.buffer_metadata_d = 0xd4;
        input.buffer_metadata_e = 0xe3;

        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.deliver_buffer == 1);
        assert(result.buffered_length == 35);
        /* Output buffer +1..+4 receives source +40C,+40B,+40E,+40D. */
        assert(result.buffer_overlay[0] == 0x20);
        assert(result.buffer_overlay[1] == 0x00);
        assert(result.buffer_overlay[2] == 0xe3);
        assert(result.buffer_overlay[3] == 0xd4);

        input.requested_length = 12;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.buffered_length == 12);
}

static void test_state_one_delivers_and_only_restarts_when_active(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 1;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_DELIVER_BUFFER);
        assert(result.deliver_buffer == 1);
        assert(result.restart_required == 0);
        assert(result.next_state == 1);

        input.active_marker = 1;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_DELIVER_BUFFER);
        assert(result.deliver_buffer == 1);
        assert(result.restart_required == 1);
}

static void test_state_two_equal_counters_returns_immediately(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 2;
        input.active_marker = 1;
        input.producer_counter = 17;
        input.consumer_counter = 17;

        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RETURN);
        assert(result.next_state == 2);
        assert(result.restart_required == 0);
        assert(result.consumer_counter_updated == 0);
}

static void test_channel_zero_requests_predicate_for_changed_counter(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 2;
        input.producer_counter = 9;
        input.consumer_counter = 8;

        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_QUERY_PREDICATE);
        assert(result.consumer_counter_updated == 1);
        assert(result.next_consumer_counter == 9);
        assert(result.next_state == 2);
        assert(result.restart_required == 0);
}

static void test_true_predicate_returns_state_two(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 2;
        input.producer_counter = 11;
        input.consumer_counter = 10;
        input.predicate_known = 1;
        input.predicate_value = 1;
        input.active_marker = 1;

        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RETURN);
        assert(result.next_state == 2);
        assert(result.consumer_counter_updated == 1);
        assert(result.next_consumer_counter == 11);
        assert(result.restart_required == 0);
}

static void test_false_predicate_enters_state_four_and_restarts(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 2;
        input.producer_counter = 12;
        input.consumer_counter = 11;
        input.predicate_known = 1;
        input.predicate_value = 0;
        input.active_marker = 1;

        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RESTART_CHANNEL);
        assert(result.next_state == 4);
        assert(result.restart_required == 1);
        assert(result.consumer_counter_updated == 1);
        assert(result.next_consumer_counter == 12);
}

static void test_nonzero_channel_predicate_is_false_without_query(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 2;
        input.channel = 1;
        input.producer_counter = 2;
        input.consumer_counter = 1;
        input.active_marker = 1;

        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RESTART_CHANNEL);
        assert(result.next_state == 4);
        assert(result.restart_required == 1);
}

static void test_state_preserves_full_32_bit_field(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        /* The Windows extension field is a dword; high bits must not alias 1. */
        input.state = 0x00000101u;
        input.active_marker = 0;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RETURN);
        assert(result.next_state == 0x00000101u);
        assert(result.deliver_buffer == 0);

        input.active_marker = 1;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RESTART_CHANNEL);
        assert(result.next_state == 0x00000101u);
}

static void test_other_states_use_common_active_check(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;

        input.state = 7;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RETURN);
        assert(result.next_state == 7);
        assert(result.restart_required == 0);

        input.active_marker = 1;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RESTART_CHANNEL);
        assert(result.next_state == 7);
        assert(result.restart_required == 1);
}

static void test_invalid_inputs_leave_result_unchanged(void)
{
        struct ub320i_callback_recovery_input input = input_base();
        struct ub320i_callback_recovery_result result;
        struct ub320i_callback_recovery_result before;

        memset(&result, 0xa5, sizeof(result));
        before = result;
        assert(ub320i_callback_recovery_decide(NULL, &result) == -EINVAL);
        assert(memcmp(&result, &before, sizeof(result)) == 0);

        input.channel = 2;
        assert(ub320i_callback_recovery_decide(&input, &result) == -EINVAL);
        assert(memcmp(&result, &before, sizeof(result)) == 0);

        input.channel = 0;
        input.active_marker = 2;
        assert(ub320i_callback_recovery_decide(&input, &result) == 0);
        assert(result.action == UB320I_CALLBACK_RETURN);
        assert(result.restart_required == 0);
        before = result;

        input.active_marker = 0;
        input.predicate_known = 2;
        assert(ub320i_callback_recovery_decide(&input, &result) == -EINVAL);
        assert(memcmp(&result, &before, sizeof(result)) == 0);

        input.predicate_known = 0;
        input.predicate_value = 2;
        assert(ub320i_callback_recovery_decide(&input, &result) == -EINVAL);
        assert(memcmp(&result, &before, sizeof(result)) == 0);
}

int main(void)
{
        test_buffered_result_length_formula_and_caps();
        test_channel_zero_predicate_requires_success_and_both_bits();
        test_state_one_buffer_length_and_overlay_order();
        test_state_one_delivers_and_only_restarts_when_active();
        test_state_two_equal_counters_returns_immediately();
        test_channel_zero_requests_predicate_for_changed_counter();
        test_true_predicate_returns_state_two();
        test_false_predicate_enters_state_four_and_restarts();
        test_nonzero_channel_predicate_is_false_without_query();
        test_state_preserves_full_32_bit_field();
        test_other_states_use_common_active_check();
        test_invalid_inputs_leave_result_unchanged();

        puts("UB320-i callback recovery decision tests: PASS");
        return 0;
}
