/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_feed_manager.h"

struct mock_stream {
        unsigned int start_calls;
        unsigned int stop_calls;
        int start_result;
        int stop_result;
};

static int mock_start(void *context)
{
        struct mock_stream *mock = context;

        mock->start_calls++;
        return mock->start_result;
}

static int mock_stop(void *context)
{
        struct mock_stream *mock = context;

        mock->stop_calls++;
        return mock->stop_result;
}

static const struct ub320i_feed_manager_ops mock_ops = {
        .start = mock_start,
        .stop = mock_stop,
};

static void test_transitions_and_duplicates(void)
{
        struct ub320i_feed_manager manager;
        struct mock_stream mock = { 0 };
        int feed_a, feed_b, unknown;

        assert(ub320i_feed_manager_init(&manager, &mock_ops, &mock) == 0);
        assert(ub320i_feed_manager_start(&manager, &feed_a) == 0);
        assert(manager.active_count == 1);
        assert(mock.start_calls == 1);
        assert(mock.stop_calls == 0);

        assert(ub320i_feed_manager_start(&manager, &feed_b) == 0);
        assert(manager.active_count == 2);
        assert(mock.start_calls == 1);

        assert(ub320i_feed_manager_start(&manager, &feed_a) == -EALREADY);
        assert(manager.active_count == 2);
        assert(ub320i_feed_manager_stop(&manager, &unknown) == -ENOENT);
        assert(manager.active_count == 2);

        assert(ub320i_feed_manager_stop(&manager, &feed_a) == 0);
        assert(manager.active_count == 1);
        assert(mock.stop_calls == 0);

        assert(ub320i_feed_manager_stop(&manager, &feed_b) == 0);
        assert(manager.active_count == 0);
        assert(mock.stop_calls == 1);
        assert(ub320i_feed_manager_stop(&manager, &feed_b) == -ENOENT);
}

static void test_transition_failures_are_retryable(void)
{
        struct ub320i_feed_manager manager;
        struct mock_stream mock = { 0 };
        int feed;

        assert(ub320i_feed_manager_init(&manager, &mock_ops, &mock) == 0);

        mock.start_result = -EIO;
        assert(ub320i_feed_manager_start(&manager, &feed) == -EIO);
        assert(manager.active_count == 0);
        assert(mock.start_calls == 1);

        mock.start_result = 0;
        assert(ub320i_feed_manager_start(&manager, &feed) == 0);
        assert(manager.active_count == 1);
        assert(mock.start_calls == 2);

        mock.stop_result = -ETIMEDOUT;
        assert(ub320i_feed_manager_stop(&manager, &feed) == -ETIMEDOUT);
        assert(manager.active_count == 0);
        assert(manager.active[0] == NULL);
        assert(manager.stream_started);
        assert(mock.stop_calls == 1);

        /* A new feed adopts the still-running stream without a second start. */
        {
                int next_feed;

                assert(ub320i_feed_manager_start(&manager, &next_feed) == 0);
                assert(manager.active_count == 1);
                assert(manager.stream_started);
                assert(mock.start_calls == 2);

                assert(ub320i_feed_manager_stop(&manager, &next_feed) ==
                       -ETIMEDOUT);
                assert(manager.active_count == 0);
                assert(manager.stream_started);
                assert(mock.stop_calls == 2);
        }

        mock.stop_result = 0;
        assert(ub320i_feed_manager_retry_stop(&manager) == 0);
        assert(manager.active_count == 0);
        assert(!manager.stream_started);
        assert(mock.stop_calls == 3);
        assert(ub320i_feed_manager_retry_stop(&manager) == 0);
        assert(mock.stop_calls == 3);
}

static void test_capacity(void)
{
        struct ub320i_feed_manager manager;
        struct mock_stream mock = { 0 };
        int feeds[UB320I_FEED_MANAGER_CAPACITY + 1];
        unsigned int i;

        assert(ub320i_feed_manager_init(&manager, &mock_ops, &mock) == 0);
        for (i = 0; i < UB320I_FEED_MANAGER_CAPACITY; i++)
                assert(ub320i_feed_manager_start(&manager, &feeds[i]) == 0);

        assert(manager.active_count == UB320I_FEED_MANAGER_CAPACITY);
        assert(mock.start_calls == 1);
        assert(ub320i_feed_manager_start(
                       &manager,
                       &feeds[UB320I_FEED_MANAGER_CAPACITY]) == -ENOSPC);
        assert(manager.active_count == UB320I_FEED_MANAGER_CAPACITY);

        for (i = 0; i < UB320I_FEED_MANAGER_CAPACITY; i++)
                assert(ub320i_feed_manager_stop(&manager, &feeds[i]) == 0);

        assert(manager.active_count == 0);
        assert(mock.stop_calls == 1);
}

static void test_invalid_arguments(void)
{
        struct ub320i_feed_manager manager;
        struct mock_stream mock = { 0 };
        int feed;

        assert(ub320i_feed_manager_init(NULL, &mock_ops, &mock) == -EINVAL);
        assert(ub320i_feed_manager_init(&manager, NULL, &mock) == -EINVAL);
        assert(ub320i_feed_manager_init(&manager, &mock_ops, NULL) == 0);
        assert(ub320i_feed_manager_start(NULL, &feed) == -EINVAL);
        assert(ub320i_feed_manager_start(&manager, NULL) == -EINVAL);
        assert(ub320i_feed_manager_stop(NULL, &feed) == -EINVAL);
        assert(ub320i_feed_manager_stop(&manager, NULL) == -EINVAL);
        assert(ub320i_feed_manager_retry_stop(NULL) == -EINVAL);
}

int main(void)
{
        test_transitions_and_duplicates();
        test_transition_failures_are_retryable();
        test_capacity();
        test_invalid_arguments();
        puts("ub320i feed manager tests: PASS");
        return 0;
}
