/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_tune_debug.h"

#define MOCK_MAX_REQUESTS 96u

struct mock {
	struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
	unsigned int request_count;
	unsigned int read_count;
	unsigned int delay_count;
	unsigned int delay_total_ms;
	/* EE:32 returns lock_value from the lock_after-th read onwards. */
	unsigned int lock_after;
	ub320i_transport_u8 lock_value;
	ub320i_transport_u8 unlocked_value;
	int fail_writes;
	int return_error;
	int fail_lock_read;
};

static int mock_control_in(void *context,
			   const struct ub320i_control_request *request,
			   ub320i_transport_u8 *response,
			   ub320i_transport_u16 response_capacity)
{
	struct mock *mock = context;

	assert(mock != NULL && request != NULL && response != NULL);
	assert(request->length <= response_capacity);
	assert(mock->request_count < MOCK_MAX_REQUESTS);
	mock->requests[mock->request_count++] = *request;

	if (mock->return_error)
		return mock->return_error;

	memset(response, 0, response_capacity);

	if (request->request == UB320I_REQ_I2C_READ) {
		assert(request->value == 0x32eeu);
		mock->read_count++;
		if (mock->fail_lock_read)
			return -EIO;
		response[0] = UB320I_I2C_STATUS_OK;
		response[1] = (mock->lock_after &&
			       mock->read_count >= mock->lock_after) ?
			      mock->lock_value : mock->unlocked_value;
		return request->length;
	}

	response[0] = mock->fail_writes ? 0x00 : UB320I_I2C_STATUS_OK;
	return request->length;
}

static void mock_delay_ms(void *context, unsigned int milliseconds)
{
	struct mock *mock = context;

	mock->delay_count++;
	mock->delay_total_ms += milliseconds;
}

static struct ub320i_transport_io mock_io(struct mock *mock)
{
	const struct ub320i_transport_io io = {
		.context = mock,
		.control_in = mock_control_in,
		.delay_ms = mock_delay_ms,
	};

	return io;
}

static void test_parse_channel(void)
{
	unsigned int ch = 0;

	assert(ub320i_tune_debug_parse_channel("13", 2, &ch) == 0 && ch == 13);
	assert(ub320i_tune_debug_parse_channel("22\n", 3, &ch) == 0 && ch == 22);
	assert(ub320i_tune_debug_parse_channel("68 \n", 4, &ch) == 0 && ch == 68);

	ch = 99;
	assert(ub320i_tune_debug_parse_channel("12", 2, &ch) == -ERANGE);
	assert(ub320i_tune_debug_parse_channel("69", 2, &ch) == -ERANGE);
	assert(ub320i_tune_debug_parse_channel("0", 1, &ch) == -ERANGE);
	assert(ub320i_tune_debug_parse_channel("", 0, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("\n", 1, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("abc", 3, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("1 3", 3, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("22x", 3, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("-22", 3, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("0022", 4, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel(NULL, 2, &ch) == -EINVAL);
	assert(ub320i_tune_debug_parse_channel("22", 2, NULL) == -EINVAL);
	assert(ch == 99); /* untouched on every failure */
}

static void test_channel_frequency_matches_table(void)
{
	unsigned int ch;

	for (ch = UB320I_TUNE_DEBUG_FIRST_CHANNEL;
	     ch <= UB320I_TUNE_DEBUG_LAST_CHANNEL; ch++) {
		const struct ub320i_tuner_channel *entry = NULL;

		assert(ub320i_tuner_lookup_frequency(
			       ub320i_tune_debug_channel_khz(ch), &entry) == 0);
		assert(entry->channel == ch);
		assert(entry->center_frequency_khz ==
		       ub320i_tune_debug_channel_khz(ch));
	}
	assert(ub320i_tune_debug_channel_khz(22) == 527000u);
}

static void test_tune_locks_on_third_poll_and_only_expected_requests(void)
{
	struct mock mock = { .lock_after = 3, .lock_value = 0x0a,
			     .unlocked_value = 0x02 };
	struct ub320i_transport_io io = mock_io(&mock);
	struct ub320i_tune_debug_result r;
	unsigned int i;

	assert(ub320i_transport_tune_debug(&io, 22, 20, 100, &r) == 0);
	assert(r.valid && r.locked && r.raw_valid);
	assert(r.channel == 22 && r.frequency_khz == 527000u);
	assert(r.polls == 3 && r.raw_status == 0x0a);
	assert(r.tune_error == 0 && r.read_error == 0);

	/* 3 gated register writes (3 requests each) + 1 apply + 3 reads. */
	assert(mock.request_count == 3u * 3u + 1u + 3u);
	assert(mock.read_count == 3);
	/* 30 ms tuner settle + two 100 ms poll gaps; no other delays. */
	assert(mock.delay_count == 3);
	assert(mock.delay_total_ms == 30u + 2u * 100u);

	/*
	 * Exact capture-backed sequence for channel 22 (registers 05/06/07 =
	 * 70/73/70): gate-open, gated target write, gate-close per register,
	 * then the ungated EE:01=02 apply, then EE:32 reads. Nothing else
	 * (no session 0x13, channel 0x06/0x07, filter, or GPIO requests).
	 */
	{
		static const struct {
			ub320i_transport_u8 request;
			ub320i_transport_u16 value;
			ub320i_transport_u16 index;
		} expected[] = {
			{ UB320I_REQ_I2C_WRITE_NO_STOP, 0x02ee, 0x0001 },
			{ UB320I_REQ_I2C_WRITE,         0x05c0, 0x0070 },
			{ UB320I_REQ_I2C_WRITE,         0x02ee, 0x0000 },
			{ UB320I_REQ_I2C_WRITE_NO_STOP, 0x02ee, 0x0001 },
			{ UB320I_REQ_I2C_WRITE,         0x06c0, 0x0073 },
			{ UB320I_REQ_I2C_WRITE,         0x02ee, 0x0000 },
			{ UB320I_REQ_I2C_WRITE_NO_STOP, 0x02ee, 0x0001 },
			{ UB320I_REQ_I2C_WRITE,         0x07c0, 0x0070 },
			{ UB320I_REQ_I2C_WRITE,         0x02ee, 0x0000 },
			{ UB320I_REQ_I2C_WRITE,         0x01ee, 0x0002 },
			{ UB320I_REQ_I2C_READ,          0x32ee, 0x0000 },
			{ UB320I_REQ_I2C_READ,          0x32ee, 0x0000 },
			{ UB320I_REQ_I2C_READ,          0x32ee, 0x0000 },
		};

		assert(mock.request_count ==
		       sizeof(expected) / sizeof(expected[0]));
		for (i = 0; i < mock.request_count; i++) {
			assert(mock.requests[i].request == expected[i].request);
			assert(mock.requests[i].value == expected[i].value);
			assert(mock.requests[i].index == expected[i].index);
		}
	}
}

static void test_status_requires_both_mask_bits(void)
{
	/* Either bit alone is not lock; both bits (even with extras) are. */
	static const ub320i_transport_u8 half[] = { 0x02, 0x08 };
	unsigned int i;

	for (i = 0; i < 2; i++) {
		struct mock mock = { .lock_after = 1, .lock_value = half[i],
				     .unlocked_value = half[i] };
		struct ub320i_transport_io io = mock_io(&mock);
		struct ub320i_tune_debug_result r;

		assert(ub320i_transport_tune_debug(&io, 13, 4, 100, &r) == 0);
		assert(r.valid && !r.locked && r.raw_valid);
		assert(r.polls == 4 && r.raw_status == half[i]);
	}
	{
		struct mock mock = { .lock_after = 1, .lock_value = 0x0b,
				     .unlocked_value = 0x00 };
		struct ub320i_transport_io io = mock_io(&mock);
		struct ub320i_tune_debug_result r;

		assert(ub320i_transport_tune_debug(&io, 13, 4, 100, &r) == 0);
		assert(r.locked && r.polls == 1 && r.raw_status == 0x0b);
	}
}

static void test_never_locking_is_a_result_not_an_error(void)
{
	struct mock mock = { .lock_after = 0, .unlocked_value = 0x00 };
	struct ub320i_transport_io io = mock_io(&mock);
	struct ub320i_tune_debug_result r;

	assert(ub320i_transport_tune_debug(&io, 40, 5, 100, &r) == 0);
	assert(r.valid && !r.locked && r.polls == 5 && r.raw_valid);
	assert(mock.read_count == 5);
	assert(mock.delay_count == 1u + 4u);
}

static void test_write_failure_stops_before_any_poll(void)
{
	struct mock mock = { .fail_writes = 1 };
	struct ub320i_transport_io io = mock_io(&mock);
	struct ub320i_tune_debug_result r;

	assert(ub320i_transport_tune_debug(&io, 22, 5, 100, &r) != 0);
	assert(r.valid && r.tune_error != 0 && r.polls == 0 && !r.raw_valid);
	assert(mock.read_count == 0);
}

static void test_status_read_failure_stops(void)
{
	struct mock mock = { .fail_lock_read = 1 };
	struct ub320i_transport_io io = mock_io(&mock);
	struct ub320i_tune_debug_result r;

	assert(ub320i_transport_tune_debug(&io, 22, 5, 100, &r) == -EIO);
	assert(r.valid && r.read_error == -EIO && !r.raw_valid && !r.locked);
}

static void test_vanished_device_is_not_retried(void)
{
	struct mock mock = { .return_error = -ENODEV };
	struct ub320i_transport_io io = mock_io(&mock);
	struct ub320i_tune_debug_result r;

	assert(ub320i_transport_tune_debug(&io, 22, 5, 100, &r) == -ENODEV);
	assert(r.valid && r.tune_error == -ENODEV && r.polls == 0);
	assert(mock.request_count == 1);
	assert(mock.delay_count == 0);
}

static void test_argument_validation_has_no_side_effects(void)
{
	struct mock mock = { 0 };
	struct ub320i_transport_io io = mock_io(&mock);
	struct ub320i_tune_debug_result r;

	assert(ub320i_transport_tune_debug(&io, 12, 5, 100, &r) == -ERANGE);
	assert(ub320i_transport_tune_debug(&io, 69, 5, 100, &r) == -ERANGE);
	assert(ub320i_transport_tune_debug(&io, 22, 0, 100, &r) == -EINVAL);
	assert(ub320i_transport_tune_debug(&io, 22, 21, 100, &r) == -EINVAL);
	assert(ub320i_transport_tune_debug(NULL, 22, 5, 100, &r) == -EINVAL);
	assert(ub320i_transport_tune_debug(&io, 22, 5, 100, NULL) == -EINVAL);
	assert(mock.request_count == 0);
}

int main(void)
{
	test_parse_channel();
	test_channel_frequency_matches_table();
	test_tune_locks_on_third_poll_and_only_expected_requests();
	test_status_requires_both_mask_bits();
	test_never_locking_is_a_result_not_an_error();
	test_write_failure_stops_before_any_poll();
	test_status_read_failure_stops();
	test_vanished_device_is_not_retried();
	test_argument_validation_has_no_side_effects();

	puts("UB320-i tune/lock debug helper tests: PASS");
	return 0;
}
