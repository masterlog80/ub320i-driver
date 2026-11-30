/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_callback_handler.h"

#define EVENT_CAPACITY 32u

enum event {
        EV_STOP_CHANNEL = 1,
        EV_RELEASE_READER,
        EV_RESET_FILTER,
        EV_RESTORE_SNAPSHOT,
        EV_START_READER,
        EV_START_CHANNEL,
        EV_CLEAR_ACTIVE,
};

struct handler_mock {
        int events[EVENT_CAPACITY];
        unsigned int event_count;
        unsigned int read_count;
        unsigned int delay_count;
        unsigned int delay_total_ms;
        int fail_read_status;
        ub320i_callback_channel_u8 read_value;
        ub320i_callback_channel_u8 parent_active;
        struct ub320i_callback_channel_state *channel_state;
};

static int record(struct handler_mock *mock, int event)
{
        assert(mock->event_count < EVENT_CAPACITY);
        mock->events[mock->event_count++] = event;
        return 0;
}

static int mock_control_in(void *context,
                           const struct ub320i_control_request *request,
                           ub320i_transport_u8 *response,
                           ub320i_transport_u16 response_capacity)
{
        struct handler_mock *mock = context;

        assert(request->request == UB320I_REQ_I2C_READ);
        assert(request->value == 0x32ee);
        assert(request->index == 0);
        assert(request->length == 2);
        assert(response_capacity >= request->length);
        mock->read_count++;
        response[0] = mock->fail_read_status ? 0x00 : 0x01;
        response[1] = mock->read_value;
        return request->length;
}

static void mock_delay(void *context, unsigned int milliseconds)
{
        struct handler_mock *mock = context;
        mock->delay_count++;
        mock->delay_total_ms += milliseconds;
}

static int mock_stop(void *context, ub320i_executor_u8 channel)
{
        (void)channel;
        return record(context, EV_STOP_CHANNEL);
}

static int mock_release(void *context, ub320i_executor_u8 channel)
{
        (void)channel;
        return record(context, EV_RELEASE_READER);
}

static int mock_reset(void *context, ub320i_executor_u8 channel,
                      ub320i_executor_u8 mode)
{
        (void)channel;
        assert(mode == 0x2a);
        return record(context, EV_RESET_FILTER);
}

static int mock_restore(void *context, ub320i_executor_u8 channel,
                        const ub320i_executor_u8 *snapshot,
                        ub320i_executor_u8 length)
{
        struct handler_mock *mock = context;
        unsigned int i;

        (void)channel;
        assert(length == UB320I_CALLBACK_CHANNEL_SNAPSHOT_SIZE);
        for (i = 0; i < length; i++)
                assert(snapshot[i] == (ub320i_executor_u8)(i + 1u));
        return record(mock, EV_RESTORE_SNAPSHOT);
}

static int mock_start_reader(void *context, ub320i_executor_u8 channel)
{
        (void)channel;
        return record(context, EV_START_READER);
}

static int mock_start_channel(void *context, ub320i_executor_u8 channel)
{
        (void)channel;
        return record(context, EV_START_CHANNEL);
}

static void mock_clear_active(void *context, ub320i_executor_u8 channel)
{
        struct handler_mock *mock = context;

        (void)channel;
        record(mock, EV_CLEAR_ACTIVE);
        mock->parent_active = 0;
        mock->channel_state->active_marker = 0;
}

static const struct ub320i_callback_executor_ops executor_ops = {
        .stop_channel = mock_stop,
        .release_reader = mock_release,
        .reset_filter = mock_reset,
        .restore_snapshot = mock_restore,
        .start_reader = mock_start_reader,
        .start_channel = mock_start_channel,
        .clear_active_markers = mock_clear_active,
};

static struct ub320i_transport_io mock_transport(struct handler_mock *mock)
{
        const struct ub320i_transport_io io = {
                .context = mock,
                .control_in = mock_control_in,
                .delay_ms = mock_delay,
        };
        return io;
}

static void init_channel(struct ub320i_callback_channel_state *state,
                         struct handler_mock *mock,
                         ub320i_callback_channel_u8 channel)
{
        unsigned int i;

        memset(state, 0, sizeof(*state));
        for (i = 0; i < UB320I_CALLBACK_CHANNEL_SNAPSHOT_SIZE; i++)
                state->snapshot[i] = (ub320i_callback_channel_u8)(i + 1u);
        mock->channel_state = state;
        mock->parent_active = 1;
        (void)channel;
}

static void init_executor(struct ub320i_callback_executor *executor,
                          struct handler_mock *mock,
                          ub320i_callback_channel_u8 channel)
{
        assert(ub320i_callback_executor_init(executor, &executor_ops, mock,
                                              channel, 1) == 0);
}

static void assert_recovery_events(const struct handler_mock *mock)
{
        static const int expected[] = {
                EV_STOP_CHANNEL, EV_RELEASE_READER, EV_RESET_FILTER,
                EV_RESTORE_SNAPSHOT, EV_START_READER, EV_START_CHANNEL,
                EV_CLEAR_ACTIVE,
        };
        unsigned int i;

        assert(mock->event_count ==
               sizeof(expected) / sizeof(expected[0]));
        for (i = 0; i < mock->event_count; i++)
                assert(mock->events[i] == expected[i]);
}

static void test_state_one_delivers_before_recovery(void)
{
        struct handler_mock mock = { .read_value = 0x0a };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);
        ub320i_callback_channel_u8 destination[
                UB320I_CALLBACK_CHANNEL_BUFFER_SIZE];
        ub320i_callback_channel_u32 copied_length = 0;
        unsigned int i;

        init_channel(&state, &mock, 0);
        state.state = 1;
        state.active_marker = 1;
        for (i = 0; i < sizeof(state.buffered); i++)
                state.buffered[i] = (ub320i_callback_channel_u8)(i + 0x30u);
        state.buffered[1] = 0x00;
        state.buffered[2] = 0x20;
        state.buffered[3] = 0xd4;
        state.buffered[4] = 0xe3;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(
                &state, 0, 64, destination, sizeof(destination),
                &copied_length, &io, &executor, 0x2a, 1u, &result) == 0);
        assert(result.next_state == 1);
        assert(result.copied_length == 35);
        assert(result.recovery_attempted == 1);
        assert(result.recovery_completed == 1);
        assert(copied_length == 35);
        assert(destination[0] == 0x30);
        assert(destination[1] == 0x20);
        assert(destination[2] == 0x00);
        assert(destination[3] == 0xe3);
        assert(destination[4] == 0xd4);
        assert(destination[5] == 0x35);
        assert(mock.read_count == 0);
        assert(mock.parent_active == 0);
        assert(state.active_marker == 0);
        assert_recovery_events(&mock);
}

static void test_state_two_equal_counters_skips_all_work(void)
{
        struct handler_mock mock = { 0 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 2;
        state.active_marker = 1;
        state.producer_counter = 17;
        state.consumer_counter = 17;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 1u, &result) == 0);
        assert(result.next_state == 2);
        assert(result.recovery_attempted == 0);
        assert(mock.read_count == 0);
        assert(mock.event_count == 0);
        assert(state.active_marker == 1);
}

static void test_state_two_true_predicate_returns_without_recovery(void)
{
        struct handler_mock mock = { .read_value = 0x0a };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 2;
        state.active_marker = 1;
        state.producer_counter = 9;
        state.consumer_counter = 8;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 1u, &result) == 0);
        assert(state.consumer_counter == 9);
        assert(state.state == 2);
        assert(result.predicate_queried == 1);
        assert(result.predicate_value == 1);
        assert(result.recovery_attempted == 0);
        assert(mock.read_count == 1);
        assert(mock.event_count == 0);
        assert(state.active_marker == 1);
}

static void test_state_two_false_predicate_sets_state_four_and_recovers(void)
{
        struct handler_mock mock = { .read_value = 0x08 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 2;
        state.active_marker = 1;
        state.producer_counter = 12;
        state.consumer_counter = 11;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 1u, &result) == 0);
        assert(state.consumer_counter == 12);
        assert(state.state == 4);
        assert(result.next_state == 4);
        assert(result.predicate_queried == 1);
        assert(result.predicate_value == 0);
        assert(result.recovery_completed == 1);
        assert(mock.read_count == 1);
        assert(mock.parent_active == 0);
        assert_recovery_events(&mock);
}

static void test_nonzero_channel_false_predicate_has_no_i2c_read(void)
{
        struct handler_mock mock = { 0 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 1);
        state.state = 2;
        state.active_marker = 1;
        state.producer_counter = 3;
        state.consumer_counter = 2;
        init_executor(&executor, &mock, 1);

        assert(ub320i_callback_handle(&state, 1, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 1u, &result) == 0);
        assert(state.consumer_counter == 3);
        assert(state.state == 4);
        assert(result.predicate_queried == 0);
        assert(result.predicate_value == 0);
        assert(mock.read_count == 0);
        assert_recovery_events(&mock);
}

static void test_other_state_uses_common_active_check(void)
{
        struct handler_mock mock = { 0 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 7;
        state.active_marker = 0;

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, NULL, 0x2a, 1u, &result) == 0);
        assert(result.next_state == 7);
        assert(result.recovery_attempted == 0);
        assert(mock.event_count == 0);

        state.active_marker = 1;
        init_executor(&executor, &mock, 0);
        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 1u, &result) == 0);
        assert(result.recovery_completed == 1);
        assert_recovery_events(&mock);
}

static void test_non_one_active_marker_does_not_restart(void)
{
        struct handler_mock mock = { 0 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 7;
        state.active_marker = 2;

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, NULL, 0x2a, 1u, &result) == 0);
        assert(result.next_state == 7);
        assert(result.recovery_attempted == 0);
        assert(mock.event_count == 0);
}

static void test_predicate_read_exhaustion_takes_false_path(void)
{
        struct handler_mock mock = { .fail_read_status = 1,
                                     .read_value = 0x0a };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 2;
        state.active_marker = 1;
        state.producer_counter = 5;
        state.consumer_counter = 4;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 1u, &result) == 0);
        assert(result.predicate_queried == 1);
        assert(result.predicate_value == 0);
        assert(state.state == 4);
        assert(mock.read_count == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1);
        assert(mock.delay_total_ms ==
               (UB320I_RETRY_MAX_ATTEMPTS - 1) * UB320I_RETRY_DELAY_MS);
        assert_recovery_events(&mock);
}

static void test_state_one_copy_capacity_failure_does_not_recover(void)
{
        struct handler_mock mock = { 0 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);
        ub320i_callback_channel_u8 destination[4];
        ub320i_callback_channel_u32 copied_length = 0x1234;

        init_channel(&state, &mock, 0);
        state.state = 1;
        state.active_marker = 1;
        state.buffered[2] = 0x20;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(
                &state, 0, 64, destination, sizeof(destination),
                &copied_length, &io, &executor, 0x2a, 1u, &result) == -EMSGSIZE);
        assert(copied_length == 0x1234);
        assert(mock.event_count == 0);
        assert(state.active_marker == 1);
}

static void test_invalid_snapshot_blocks_recovery(void)
{
        struct handler_mock mock = { 0 };
        struct ub320i_callback_channel_state state;
        struct ub320i_callback_executor executor;
        struct ub320i_callback_handler_result result;
        struct ub320i_transport_io io = mock_transport(&mock);

        init_channel(&state, &mock, 0);
        state.state = 7;
        state.active_marker = 1;
        init_executor(&executor, &mock, 0);

        assert(ub320i_callback_handle(&state, 0, 0, NULL, 0, NULL,
                                      &io, &executor, 0x2a, 0u,
                                      &result) == -ENODATA);
        assert(result.recovery_attempted == 0);
        assert(state.active_marker == 1);
        assert(executor.state == UB320I_CALLBACK_EXECUTOR_IDLE);
        assert(mock.event_count == 0);
}
 
int main(void)
{
        test_state_one_delivers_before_recovery();
        test_state_two_equal_counters_skips_all_work();
        test_state_two_true_predicate_returns_without_recovery();
        test_state_two_false_predicate_sets_state_four_and_recovers();
        test_nonzero_channel_false_predicate_has_no_i2c_read();
        test_other_state_uses_common_active_check();
        test_non_one_active_marker_does_not_restart();
        test_predicate_read_exhaustion_takes_false_path();
        test_state_one_copy_capacity_failure_does_not_recover();
        test_invalid_snapshot_blocks_recovery();

        puts("UB320-i callback handler orchestration tests: PASS");
        return 0;
}
