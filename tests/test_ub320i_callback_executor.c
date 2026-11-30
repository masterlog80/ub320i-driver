/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_callback_executor.h"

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

struct mock {
        int events[EVENT_CAPACITY];
        unsigned int count;
        int fail_event;
        int fail_error;
        unsigned int fail_occurrence;
        unsigned int occurrence;
        int rollback_release_error;
        unsigned int release_calls;
        unsigned int snapshot_length;
        unsigned int filter_mode;
        unsigned int channel;
        int cleared;
        ub320i_executor_u8 expected_snapshot[UB320I_CALLBACK_SNAPSHOT_SIZE];
};

static int record(struct mock *mock, int event)
{
        assert(mock->count < EVENT_CAPACITY);
        mock->events[mock->count++] = event;
        mock->occurrence++;
        if (mock->fail_event == event &&
            mock->occurrence == mock->fail_occurrence)
                return mock->fail_error;
        return 0;
}

static int mock_stop(void *context, ub320i_executor_u8 channel)
{
        struct mock *mock = context;
        mock->channel = channel;
        return record(mock, EV_STOP_CHANNEL);
}

static int mock_release(void *context, ub320i_executor_u8 channel)
{
        struct mock *mock = context;
        assert(channel == mock->channel);
        mock->release_calls++;
        if (mock->release_calls > 1 && mock->rollback_release_error)
                return mock->rollback_release_error;
        return record(mock, EV_RELEASE_READER);
}

static int mock_reset(void *context, ub320i_executor_u8 channel,
                      ub320i_executor_u8 mode)
{
        struct mock *mock = context;
        assert(channel == mock->channel);
        mock->filter_mode = mode;
        return record(mock, EV_RESET_FILTER);
}

static int mock_restore(void *context, ub320i_executor_u8 channel,
                        const ub320i_executor_u8 *snapshot,
                        ub320i_executor_u8 length)
{
        struct mock *mock = context;
        assert(channel == mock->channel);
        mock->snapshot_length = length;
        assert(memcmp(snapshot, mock->expected_snapshot, length) == 0);
        return record(mock, EV_RESTORE_SNAPSHOT);
}

static int mock_start_reader(void *context, ub320i_executor_u8 channel)
{
        struct mock *mock = context;
        assert(channel == mock->channel);
        return record(mock, EV_START_READER);
}

static int mock_start_channel(void *context, ub320i_executor_u8 channel)
{
        struct mock *mock = context;
        assert(channel == mock->channel);
        return record(mock, EV_START_CHANNEL);
}

static void mock_clear(void *context, ub320i_executor_u8 channel)
{
        struct mock *mock = context;
        assert(channel == mock->channel);
        mock->events[mock->count++] = EV_CLEAR_ACTIVE;
        mock->cleared = 1;
}

static const struct ub320i_callback_executor_ops mock_ops = {
        .stop_channel = mock_stop,
        .release_reader = mock_release,
        .reset_filter = mock_reset,
        .restore_snapshot = mock_restore,
        .start_reader = mock_start_reader,
        .start_channel = mock_start_channel,
        .clear_active_markers = mock_clear,
};

static void init_mock(struct mock *mock)
{
        unsigned int i;
        memset(mock, 0, sizeof(*mock));
        for (i = 0; i < UB320I_CALLBACK_SNAPSHOT_SIZE; i++)
                mock->expected_snapshot[i] = (ub320i_executor_u8)(i * 3u + 1u);
}

static void assert_events(const struct mock *mock,
                          const int *expected, unsigned int count)
{
        unsigned int i;
        assert(mock->count == count);
        for (i = 0; i < count; i++)
                assert(mock->events[i] == expected[i]);
}

static void test_successful_recovery_order(void)
{
        static const int expected[] = {
                EV_STOP_CHANNEL, EV_RELEASE_READER, EV_RESET_FILTER,
                EV_RESTORE_SNAPSHOT, EV_START_READER, EV_START_CHANNEL,
                EV_CLEAR_ACTIVE,
        };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 0x2a, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == 0);
        assert(executor.state == UB320I_CALLBACK_EXECUTOR_COMPLETE);
        assert(executor.reader_owned == 1);
        assert(executor.channel_stopped == 1);
        assert(executor.last_error == 0 && executor.cleanup_error == 0);
        assert(mock.filter_mode == 0x2a);
        assert(mock.snapshot_length == UB320I_CALLBACK_SNAPSHOT_SIZE);
        assert(mock.cleared == 1);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
        assert(ub320i_callback_executor_run(
                &executor, 0x2a, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -EBUSY);
}

static void test_stop_failure_still_releases_reader_and_stops(void)
{
        static const int expected[] = { EV_STOP_CHANNEL, EV_RELEASE_READER };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_STOP_CHANNEL;
        mock.fail_occurrence = 1;
        mock.fail_error = -EREMOTEIO;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -EREMOTEIO);
        assert(executor.state == UB320I_CALLBACK_EXECUTOR_FAILED);
        assert(executor.failed_stage ==
               UB320I_CALLBACK_EXECUTOR_STOPPING_CHANNEL);
        assert(executor.reader_owned == 0);
        assert(executor.channel_stopped == 0);
        assert(!mock.cleared);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_reader_release_failure_stops_before_reset(void)
{
        static const int expected[] = { EV_STOP_CHANNEL, EV_RELEASE_READER };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_RELEASE_READER;
        mock.fail_occurrence = 2;
        mock.fail_error = -ETIMEDOUT;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -ETIMEDOUT);
        assert(executor.failed_stage ==
               UB320I_CALLBACK_EXECUTOR_RELEASING_READER);
        assert(executor.reader_owned == 1);
        assert(executor.cleanup_error == -ETIMEDOUT);
        assert(!mock.cleared);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_filter_reset_failure_does_not_restore_or_restart(void)
{
        static const int expected[] = {
                EV_STOP_CHANNEL, EV_RELEASE_READER, EV_RESET_FILTER,
        };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_RESET_FILTER;
        mock.fail_occurrence = 3;
        mock.fail_error = -EIO;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -EIO);
        assert(executor.failed_stage ==
               UB320I_CALLBACK_EXECUTOR_RESETTING_FILTER);
        assert(executor.reader_owned == 0);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_partial_snapshot_restore_is_terminal(void)
{
        static const int expected[] = {
                EV_STOP_CHANNEL, EV_RELEASE_READER, EV_RESET_FILTER,
                EV_RESTORE_SNAPSHOT,
        };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_RESTORE_SNAPSHOT;
        mock.fail_occurrence = 4;
        mock.fail_error = -EREMOTEIO;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -EREMOTEIO);
        assert(executor.failed_stage ==
               UB320I_CALLBACK_EXECUTOR_RESTORING_SNAPSHOT);
        assert(executor.state == UB320I_CALLBACK_EXECUTOR_FAILED);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_reader_start_failure_is_terminal(void)
{
        static const int expected[] = {
                EV_STOP_CHANNEL, EV_RELEASE_READER, EV_RESET_FILTER,
                EV_RESTORE_SNAPSHOT, EV_START_READER,
        };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_START_READER;
        mock.fail_occurrence = 5;
        mock.fail_error = -ENOMEM;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -ENOMEM);
        assert(executor.failed_stage ==
               UB320I_CALLBACK_EXECUTOR_STARTING_READER);
        assert(executor.reader_owned == 0);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_channel_start_failure_releases_new_reader(void)
{
        static const int expected[] = {
                EV_STOP_CHANNEL, EV_RELEASE_READER, EV_RESET_FILTER,
                EV_RESTORE_SNAPSHOT, EV_START_READER, EV_START_CHANNEL,
                EV_RELEASE_READER,
        };
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_START_CHANNEL;
        mock.fail_occurrence = 6;
        mock.fail_error = -EREMOTEIO;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -EREMOTEIO);
        assert(executor.failed_stage ==
               UB320I_CALLBACK_EXECUTOR_STARTING_CHANNEL);
        assert(executor.reader_owned == 0);
        assert(executor.cleanup_error == 0);
        assert(!mock.cleared);
        assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_channel_start_failure_preserves_rollback_error(void)
{
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        mock.fail_event = EV_START_CHANNEL;
        mock.fail_occurrence = 6;
        mock.fail_error = -EREMOTEIO;
        mock.rollback_release_error = -ETIMEDOUT;
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 1u) == -EREMOTEIO);
        assert(executor.reader_owned == 1);
        assert(executor.cleanup_error == -ETIMEDOUT);
        assert(executor.state == UB320I_CALLBACK_EXECUTOR_FAILED);
}

static void test_invalid_snapshot_has_no_side_effects(void)
{
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 1) == 0);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE, 0u) == -ENODATA);
        assert(executor.state == UB320I_CALLBACK_EXECUTOR_IDLE);
        assert(executor.reader_owned == 1);
        assert(mock.count == 0);
}

static void test_validation_and_initial_ownership(void)
{
        struct mock mock;
        struct ub320i_callback_executor executor;

        init_mock(&mock);
        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              0, 0) == -EINVAL);
        assert(mock.count == 0);

        assert(ub320i_callback_executor_init(&executor, &mock_ops, &mock,
                                              2, 1) == -EINVAL);
        assert(ub320i_callback_executor_run(
                &executor, 1, mock.expected_snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE - 1u, 1u) == -EINVAL);
        assert(mock.count == 0);
}

int main(void)
{
        test_successful_recovery_order();
        test_stop_failure_still_releases_reader_and_stops();
        test_reader_release_failure_stops_before_reset();
        test_filter_reset_failure_does_not_restore_or_restart();
        test_partial_snapshot_restore_is_terminal();
        test_reader_start_failure_is_terminal();
        test_channel_start_failure_releases_new_reader();
        test_channel_start_failure_preserves_rollback_error();
        test_validation_and_initial_ownership();
        test_invalid_snapshot_has_no_side_effects();

        puts("UB320-i callback recovery executor tests: PASS");
        return 0;
}
