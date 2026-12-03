/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_stream_lifecycle.h"

#define MOCK_EVENT_CAPACITY 32u

enum mock_event {
	MOCK_PARAMETERS = 1,
	MOCK_FILTER_PREPARE,
	MOCK_OPAQUE_12,
	MOCK_READER_START,
	MOCK_CHANNEL_START,
	MOCK_FILTER_RUN_ENABLE,
	MOCK_CHANNEL_STOP,
	MOCK_READER_STOP,
	MOCK_ARM,
};

struct lifecycle_mock {
	int events[MOCK_EVENT_CAPACITY];
	unsigned int event_count;
	int fail_event;
	unsigned int fail_remaining;
	int fail_error;
	int fail_event2;
	unsigned int fail_remaining2;
	int fail_error2;
};

static int mock_record(struct lifecycle_mock *mock, int event)
{
	assert(mock != NULL);
	assert(mock->event_count < MOCK_EVENT_CAPACITY);
	mock->events[mock->event_count++] = event;

	if (mock->fail_event == event && mock->fail_remaining) {
		mock->fail_remaining--;
		return mock->fail_error;
	}
	if (mock->fail_event2 == event && mock->fail_remaining2) {
		mock->fail_remaining2--;
		return mock->fail_error2;
	}
	return 0;
}

static int mock_parameters(void *context)
{
	return mock_record(context, MOCK_PARAMETERS);
}

static int mock_filter_prepare(void *context)
{
	return mock_record(context, MOCK_FILTER_PREPARE);
}

static int mock_opaque_12(void *context)
{
	return mock_record(context, MOCK_OPAQUE_12);
}

static int mock_reader_start(void *context)
{
	return mock_record(context, MOCK_READER_START);
}

static int mock_channel_start(void *context)
{
	return mock_record(context, MOCK_CHANNEL_START);
}

static int mock_filter_run(void *context, bool enabled)
{
	assert(enabled);
	return mock_record(context, MOCK_FILTER_RUN_ENABLE);
}

static int mock_arm(void *context)
{
	return mock_record(context, MOCK_ARM);
}

static int mock_channel_stop(void *context)
{
	return mock_record(context, MOCK_CHANNEL_STOP);
}

static int mock_reader_stop(void *context)
{
	return mock_record(context, MOCK_READER_STOP);
}

static const struct ub320i_stream_lifecycle_ops mock_ops = {
	.initialize_parameters = mock_parameters,
	.prepare_filter = mock_filter_prepare,
	.pre_parameter_control = mock_opaque_12,
	.start_reader = mock_reader_start,
	.start_channel = mock_channel_start,
	.enable_filter_run = mock_filter_run,
	.stop_channel = mock_channel_stop,
	.stop_reader = mock_reader_stop,
};

static const struct ub320i_stream_lifecycle_ops mock_ops_with_arm = {
	.initialize_parameters = mock_parameters,
	.prepare_filter = mock_filter_prepare,
	.pre_parameter_control = mock_opaque_12,
	.start_reader = mock_reader_start,
	.start_channel = mock_channel_start,
	.enable_filter_run = mock_filter_run,
	.arm_stream = mock_arm,
	.stop_channel = mock_channel_stop,
	.stop_reader = mock_reader_stop,
};

static void assert_events(const struct lifecycle_mock *mock,
			  const int *expected, unsigned int count)
{
	unsigned int i;

	assert(mock->event_count == count);
	for (i = 0; i < count; i++)
		assert(mock->events[i] == expected[i]);
}

static void test_successful_start_and_stop_order(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS,
		MOCK_READER_START,
		MOCK_CHANNEL_START,
		MOCK_FILTER_RUN_ENABLE,
		MOCK_CHANNEL_STOP,
		MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_RUNNING);
	assert(lifecycle.reader_started);
	assert(lifecycle.channel_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EBUSY);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_STOPPED);
	assert(!lifecycle.reader_started);
	assert(!lifecycle.channel_started);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_parameter_failure_has_no_reader_side_effect(void)
{
	static const int expected[] = {
                MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS
        };
	struct lifecycle_mock mock = {
		.fail_event = MOCK_PARAMETERS,
		.fail_remaining = 1,
		.fail_error = -EIO,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	/* A no-op stop cannot certify/reset partially written device state. */
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert_events(&mock, expected, (sizeof(expected) / sizeof(expected[0])));
}

static void test_filter_prepare_failure_has_no_reader_side_effect(void)
{
	static const int expected[] = { MOCK_FILTER_PREPARE };
	struct lifecycle_mock mock = {
		.fail_event = MOCK_FILTER_PREPARE,
		.fail_remaining = 1,
		.fail_error = -EREMOTEIO,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EREMOTEIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_reader_start_failure_is_all_or_nothing(void)
{
	static const int expected[] = { MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START };
	struct lifecycle_mock mock = {
		.fail_event = MOCK_READER_START,
		.fail_remaining = 1,
		.fail_error = -ENOMEM,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -ENOMEM);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert_events(&mock, expected, (sizeof(expected) / sizeof(expected[0])));
}

static void test_channel_start_failure_stops_possible_channel_then_reader(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START, MOCK_CHANNEL_START,
		MOCK_CHANNEL_STOP, MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = {
		.fail_event = MOCK_CHANNEL_START,
		.fail_remaining = 1,
		.fail_error = -EREMOTEIO,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EREMOTEIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert_events(&mock, expected, (sizeof(expected) / sizeof(expected[0])));
}

static void test_failed_channel_start_retains_uncertain_channel_for_retry(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START,
		MOCK_CHANNEL_START, MOCK_CHANNEL_STOP, MOCK_READER_STOP,
		MOCK_CHANNEL_STOP,
	};
	struct lifecycle_mock mock = {
		.fail_event = MOCK_CHANNEL_START,
		.fail_remaining = 1,
		.fail_error = -EREMOTEIO,
		.fail_event2 = MOCK_CHANNEL_STOP,
		.fail_remaining2 = 1,
		.fail_error2 = -ETIMEDOUT,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EREMOTEIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(lifecycle.last_start_error == -EREMOTEIO);
	assert(lifecycle.last_cleanup_error == -ETIMEDOUT);
	assert(lifecycle.channel_started);
	assert(!lifecycle.reader_started);

	/* Retry cleanup, but retain the failed-start latch until device reset. */
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EBUSY);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.channel_started && !lifecycle.reader_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert_events(&mock, expected, (sizeof(expected) / sizeof(expected[0])));
}

static void test_filter_run_failure_stops_channel_then_reader(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START, MOCK_CHANNEL_START,
		MOCK_FILTER_RUN_ENABLE, MOCK_CHANNEL_STOP, MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = {
		.fail_event = MOCK_FILTER_RUN_ENABLE,
		.fail_remaining = 1,
		.fail_error = -EIO,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert_events(&mock, expected, (sizeof(expected) / sizeof(expected[0])));
}

static void test_stop_attempts_reader_even_if_channel_stop_fails(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START, MOCK_CHANNEL_START,
		MOCK_FILTER_RUN_ENABLE, MOCK_CHANNEL_STOP, MOCK_READER_STOP,
		MOCK_CHANNEL_STOP,
	};
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);

	mock.fail_event = MOCK_CHANNEL_STOP;
	mock.fail_remaining = 1;
	mock.fail_error = -ETIMEDOUT;
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == -ETIMEDOUT);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(lifecycle.channel_started);
	assert(!lifecycle.reader_started);

	/* A later stop retries the still-owned channel cleanup. */
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EBUSY);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_STOPPED);
	assert(!lifecycle.channel_started && !lifecycle.reader_started);
	assert_events(&mock, expected, (sizeof(expected) / sizeof(expected[0])));
}


static void test_reader_stop_failure_is_retryable(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START, MOCK_CHANNEL_START,
		MOCK_FILTER_RUN_ENABLE, MOCK_CHANNEL_STOP, MOCK_READER_STOP,
		MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);

	mock.fail_event = MOCK_READER_STOP;
	mock.fail_remaining = 1;
	mock.fail_error = -ETIMEDOUT;
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == -ETIMEDOUT);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.channel_started);
	assert(lifecycle.reader_started);

	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EBUSY);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_STOPPED);
	assert(!lifecycle.channel_started && !lifecycle.reader_started);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}


static void test_start_rollback_cleanup_failure_is_retryable(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS, MOCK_READER_START,
		MOCK_CHANNEL_START, MOCK_FILTER_RUN_ENABLE,
		MOCK_CHANNEL_STOP, MOCK_READER_STOP, MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = {
		.fail_event = MOCK_FILTER_RUN_ENABLE,
		.fail_remaining = 1,
		.fail_error = -EIO,
		.fail_event2 = MOCK_READER_STOP,
		.fail_remaining2 = 1,
		.fail_error2 = -ETIMEDOUT,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);

	/* Preserve the original start error while retaining failed cleanup state. */
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(lifecycle.last_start_error == -EIO);
	assert(lifecycle.last_cleanup_error == -ETIMEDOUT);
	assert(!lifecycle.channel_started);
	assert(lifecycle.reader_started);

	/* A later stop retries the still-owned reader resource. */
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EBUSY);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.channel_started && !lifecycle.reader_started);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EUCLEAN);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_init_rejects_incomplete_operations(void)
{
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;
	struct ub320i_stream_lifecycle_ops incomplete = mock_ops;

	incomplete.stop_reader = NULL;
	assert(ub320i_stream_lifecycle_init(&lifecycle, NULL, &mock) == -EINVAL);
	assert(ub320i_stream_lifecycle_init(&lifecycle, &incomplete,
					    &mock) == -EINVAL);
	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, NULL) == 0);
}

static void test_optional_opaque_12_callback_can_be_omitted(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_PARAMETERS, MOCK_READER_START,
		MOCK_CHANNEL_START, MOCK_FILTER_RUN_ENABLE,
		MOCK_CHANNEL_STOP, MOCK_READER_STOP,
	};
	struct ub320i_stream_lifecycle_ops ops = mock_ops;
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;

	ops.pre_parameter_control = NULL;
	assert(ub320i_stream_lifecycle_init(&lifecycle, &ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_opaque_12_failure_prevents_parameter_and_reader_start(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12,
	};
	struct lifecycle_mock mock = {
		.fail_event = MOCK_OPAQUE_12,
		.fail_remaining = 1,
		.fail_error = -EREMOTEIO,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EREMOTEIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_disconnected_lifecycle_drops_unreachable_device_state(void)
{
        struct lifecycle_mock mock = { 0 };
        struct ub320i_stream_lifecycle lifecycle;

        assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
        assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);
        ub320i_stream_lifecycle_mark_disconnected(&lifecycle);
        assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_STOPPED);
        assert(!lifecycle.reader_started && !lifecycle.channel_started);
        assert(!lifecycle.start_failed);
        /* No stop callback is called: the interface is already gone. */
        assert(mock.event_count == 6);
}

static void test_arm_runs_after_run_bit_and_before_running(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS,
		MOCK_READER_START, MOCK_CHANNEL_START, MOCK_FILTER_RUN_ENABLE,
		MOCK_ARM, MOCK_CHANNEL_STOP, MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops_with_arm,
					    &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_RUNNING);
	assert(ub320i_stream_lifecycle_stop(&lifecycle) == 0);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
}

static void test_arm_failure_rolls_back_and_latches(void)
{
	static const int expected[] = {
		MOCK_FILTER_PREPARE, MOCK_OPAQUE_12, MOCK_PARAMETERS,
		MOCK_READER_START, MOCK_CHANNEL_START, MOCK_FILTER_RUN_ENABLE,
		MOCK_ARM, MOCK_CHANNEL_STOP, MOCK_READER_STOP,
	};
	struct lifecycle_mock mock = {
		.fail_event = MOCK_ARM, .fail_remaining = 1, .fail_error = -EIO,
	};
	struct ub320i_stream_lifecycle lifecycle;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops_with_arm,
					    &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == -EIO);
	assert(lifecycle.state == UB320I_STREAM_LIFECYCLE_FAILED);
	assert(lifecycle.start_failed && lifecycle.last_start_error == -EIO);
	assert(!lifecycle.reader_started && !lifecycle.channel_started);
	assert_events(&mock, expected, sizeof(expected) / sizeof(expected[0]));
	/* A failed start is not silently reusable. */
	assert(ub320i_stream_lifecycle_start(&lifecycle) != 0);
}

static void test_ops_without_arm_are_unchanged(void)
{
	struct lifecycle_mock mock = { 0 };
	struct ub320i_stream_lifecycle lifecycle;
	unsigned int i;

	assert(ub320i_stream_lifecycle_init(&lifecycle, &mock_ops, &mock) == 0);
	assert(ub320i_stream_lifecycle_start(&lifecycle) == 0);
	for (i = 0; i < mock.event_count; i++)
		assert(mock.events[i] != MOCK_ARM);
}

int main(void)
{
	test_successful_start_and_stop_order();
	test_arm_runs_after_run_bit_and_before_running();
	test_arm_failure_rolls_back_and_latches();
	test_ops_without_arm_are_unchanged();
	test_optional_opaque_12_callback_can_be_omitted();
	test_opaque_12_failure_prevents_parameter_and_reader_start();
	test_parameter_failure_has_no_reader_side_effect();
	test_filter_prepare_failure_has_no_reader_side_effect();
	test_reader_start_failure_is_all_or_nothing();
	test_channel_start_failure_stops_possible_channel_then_reader();
	test_failed_channel_start_retains_uncertain_channel_for_retry();
	test_filter_run_failure_stops_channel_then_reader();
	test_stop_attempts_reader_even_if_channel_stop_fails();
	test_reader_stop_failure_is_retryable();
	test_start_rollback_cleanup_failure_is_retryable();
	test_disconnected_lifecycle_drops_unreachable_device_state();
	test_init_rejects_incomplete_operations();

	printf("UB320-i stream lifecycle tests: PASS\n");
	return 0;
}
