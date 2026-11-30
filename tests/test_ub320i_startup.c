/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_startup.h"

#define MOCK_MAX_REQUESTS 256
#define MOCK_MAX_DELAYS 128

struct mock_startup {
	struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
	unsigned int request_count;
	unsigned int delays[MOCK_MAX_DELAYS];
	unsigned int delay_count;
	unsigned int delay_total_ms;
	unsigned int capability_attempts;
	unsigned int capability_success_on_attempt;
	unsigned int ee01_attempts;
	unsigned int fail_ee01_before_success;
	unsigned int fail_target;
	ub320i_transport_u8 fail_address;
	ub320i_transport_u8 fail_reg;
};

static int mock_control_in(void *context,
			   const struct ub320i_control_request *request,
			   ub320i_transport_u8 *response,
			   ub320i_transport_u16 response_capacity)
{
	struct mock_startup *mock = context;
	ub320i_transport_u8 status = 0x01;

	assert(mock != NULL);
	assert(request != NULL);
	assert(response != NULL);
	assert(request->length <= response_capacity);
	assert(mock->request_count < MOCK_MAX_REQUESTS);
	mock->requests[mock->request_count++] = *request;

	switch (request->request) {
	case UB320I_REQ_GPIO_UPDATE:
		switch (request->value) {
		case 0x0c00:
		case 0xf000:
			response[0] = 0x03;
			break;
		case 0xf4f4:
			response[0] = 0xf7;
			break;
		case 0x10ff:
			response[0] = 0xf7;
			break;
		case 0x1000:
			response[0] = 0xe7;
			break;
		case 0x0400:
			response[0] = 0xf3;
			break;
		case 0x0808:
			response[0] = 0x0b;
			break;
		default:
			assert(0 && "unexpected GPIO request value");
			return -EINVAL;
		}
		return 1;

	case UB320I_REQ_I2C_READ:
		assert(request->value == 0x095a);
		assert(request->index == 0);
		assert(request->length == 2);
		mock->capability_attempts++;
		/*
		 * The captured device always returns status 0x00. A configurable
		 * success attempt exercises the opposite capability branch.
		 */
		response[0] = (mock->capability_success_on_attempt &&
			       mock->capability_attempts >=
			       mock->capability_success_on_attempt) ? 0x01 : 0x00;
		response[1] = 0x11;
		return 2;

	case UB320I_REQ_I2C_WRITE:
		if (request->value == 0x01ee && request->index == 0x0001) {
			mock->ee01_attempts++;
			if (mock->ee01_attempts <=
			    mock->fail_ee01_before_success)
				status = 0x00;
		}
		if (mock->fail_target &&
		    (request->value & 0xffu) == mock->fail_address &&
		    (request->value >> 8) == mock->fail_reg)
			status = 0x00;
		response[0] = status;
		if (request->length > 1)
			response[1] = (ub320i_transport_u8)(request->value >> 8);
		return request->length;

	case UB320I_REQ_I2C_WRITE_NO_STOP:
		response[0] = 0x01;
		response[1] = (ub320i_transport_u8)(request->value >> 8);
		return request->length;

	case UB320I_REQ_PARAMETER_WRITE:
		assert(request->index == 0);
		assert(request->length == 1);
		response[0] = 0x01;
		return 1;

	default:
		assert(0 && "unexpected USB request");
		return -EINVAL;
	}
}

static void mock_delay_ms(void *context, unsigned int milliseconds)
{
	struct mock_startup *mock = context;

	assert(mock != NULL);
	assert(mock->delay_count < MOCK_MAX_DELAYS);
	mock->delays[mock->delay_count++] = milliseconds;
	mock->delay_total_ms += milliseconds;
}

static struct ub320i_transport_io make_io(struct mock_startup *mock)
{
	const struct ub320i_transport_io io = {
		.context = mock,
		.control_in = mock_control_in,
		.delay_ms = mock_delay_ms,
	};

	return io;
}

static void test_capability_probe_success_after_retries(void)
{
	struct mock_startup mock = {
		.capability_success_on_attempt = 3,
	};
	struct ub320i_transport_io io = make_io(&mock);
	struct ub320i_startup_report report;

	assert(ub320i_transport_capability_probe(&io, &report) == 0);
	assert(report.capability_supported == 1);
	assert(report.capability_value == 0x11);
	assert(report.capability_attempts == 3);
	assert(report.capability_last_error == 0);
	assert(mock.capability_attempts == 3);
	assert(mock.request_count == 3);
	assert(mock.delay_count == 2);
	assert(mock.delay_total_ms == 2 * UB320I_RETRY_DELAY_MS);
}

static void test_secondary_helper_sequence(void)
{
	static const ub320i_transport_u8 ee_regs[] = {
		0x01, 0x05, 0x06, 0x4d, 0xa1, 0xa5, 0xac, 0xad, 0xae, 0xaf,
		0xb9, 0xbd, 0xc0, 0xc4, 0xc5, 0x08, 0x09, 0x01, 0x15,
	};
	static const ub320i_transport_u8 ee_values[] = {
		0x01, 0x01, 0x70, 0x08, 0x40, 0x4c, 0x01, 0x00, 0x43, 0x03,
		0xd9, 0xe9, 0x1c, 0x20, 0x03, 0x29, 0x11, 0x02, 0x00,
	};
	static const ub320i_transport_u8 c0_regs[] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	};
	static const ub320i_transport_u8 c0_values[] = {
		0x10, 0xf1, 0xd8, 0x9d, 0x09, 0x70, 0x67, 0xa0,
	};
	struct mock_startup mock = { 0 };
	struct ub320i_transport_io io = make_io(&mock);
	unsigned int pos = 0;
	unsigned int i;

	assert(ub320i_transport_secondary_startup_helper(&io) == 0);
	assert(mock.request_count == 19 + 8 * 3);

	for (i = 0; i < 19; i++) {
		const struct ub320i_control_request *r = &mock.requests[pos++];

		assert(r->request == UB320I_REQ_I2C_WRITE);
		assert(r->value == ((ub320i_transport_u16)ee_regs[i] << 8 | 0xee));
		assert(r->index == ee_values[i]);
		assert(r->length == 2);
	}

	for (i = 0; i < 8; i++) {
		const struct ub320i_control_request *open = &mock.requests[pos++];
		const struct ub320i_control_request *target = &mock.requests[pos++];
		const struct ub320i_control_request *close = &mock.requests[pos++];

		assert(open->request == UB320I_REQ_I2C_WRITE_NO_STOP);
		assert(open->value == 0x02ee);
		assert(open->index == 0x0001);
		assert(open->length == 2);

		assert(target->request == UB320I_REQ_I2C_WRITE);
		assert(target->value == ((ub320i_transport_u16)c0_regs[i] << 8 | 0xc0));
		assert(target->index == c0_values[i]);
		assert(target->length == 2);

		assert(close->request == UB320I_REQ_I2C_WRITE);
		assert(close->value == 0x02ee);
		assert(close->index == 0x0000);
		assert(close->length == 2);
	}

	assert(pos == mock.request_count);
	assert(mock.delay_count == 2);
	assert(mock.delay_total_ms == 20);
}

static void test_secondary_helper_aborts_after_failed_operation(void)
{
	struct mock_startup mock = {
		.fail_address = 0xee,
		.fail_reg = 0x06,
		.fail_target = 1,
	};
	struct ub320i_transport_io io = make_io(&mock);

	assert(ub320i_transport_secondary_startup_helper(&io) == -EREMOTEIO);
	assert(mock.request_count == 2 + UB320I_RETRY_MAX_ATTEMPTS);
	assert(mock.requests[0].value == 0x01ee);
	assert(mock.requests[1].value == 0x05ee);
	assert(mock.requests[2].value == 0x06ee);
	assert(mock.requests[mock.request_count - 1].value == 0x06ee);
	assert(mock.delay_count == 1 + UB320I_RETRY_MAX_ATTEMPTS - 1);
	assert(mock.delay_total_ms == 10 + 9 * UB320I_RETRY_DELAY_MS);
}

static void test_startup_fallback_and_second_helper(void)
{
	struct mock_startup mock = {
		/* First call fails ten times; recovery call succeeds on attempt five. */
		.fail_ee01_before_success = 14,
	};
	struct ub320i_transport_io io = make_io(&mock);
	struct ub320i_startup_report report;
	static const ub320i_transport_u16 expected_initial_gpio[] = {
		0x0c00, 0xf4f4, 0x10ff, 0x1000, 0x10ff,
	};
	static const ub320i_transport_u16 expected_recovery_gpio[] = {
		0x0400, 0xf000, 0x0808, 0x0c00, 0xf4f4,
	};
	unsigned int i;
	unsigned int cap_count = 0;
	unsigned int ee01_count = 0;
	unsigned int gpio_count = 0;

	assert(ub320i_transport_run_startup(&io,
		UB320I_STARTUP_DEVICE_TYPE_11, 0, &report) == 0);

	assert(report.capability_supported == 0);
	assert(report.capability_attempts == 10);
	assert(report.capability_last_error == -EREMOTEIO);
	assert(report.helper_invocations == 2);
	assert(report.helper_results[0] == -EREMOTEIO);
	assert(report.helper_results[1] == 0);
	assert(report.recovery_path_used == 1);
	assert(report.gpio_readback_count == 10);
	assert(mock.capability_attempts == 10);
	assert(mock.ee01_attempts == 15);

	/* First five USB operations are the initial GPIO mode and type-0x11 pulse. */
	for (i = 0; i < 5; i++) {
		assert(mock.requests[i].request == UB320I_REQ_GPIO_UPDATE);
		assert(mock.requests[i].value == expected_initial_gpio[i]);
	}

	/* The 10 capability responses are followed by 10 failed EE:01 attempts. */
	for (i = 5; i < 15; i++)
		assert(mock.requests[i].request == UB320I_REQ_I2C_READ);
	for (i = 15; i < 25; i++) {
		assert(mock.requests[i].request == UB320I_REQ_I2C_WRITE);
		assert(mock.requests[i].value == 0x01ee);
		assert(mock.requests[i].index == 0x0001);
	}

	/* Then the GPIO recovery phase begins. */
	for (i = 25; i < 30; i++) {
		assert(mock.requests[i].request == UB320I_REQ_GPIO_UPDATE);
		assert(mock.requests[i].value == expected_recovery_gpio[i - 25]);
	}

	/* Second helper: first EE write is four failures, then success. */
	for (i = 30; i < 35; i++) {
		assert(mock.requests[i].request == UB320I_REQ_I2C_WRITE);
		assert(mock.requests[i].value == 0x01ee);
		assert(mock.requests[i].index == 0x0001);
	}

	/* Verify two delay points in helper and no accidental extra group replay. */
	for (i = 0; i < mock.request_count; i++) {
		if (mock.requests[i].request == UB320I_REQ_I2C_READ)
			cap_count++;
		if (mock.requests[i].request == UB320I_REQ_I2C_WRITE &&
		    mock.requests[i].value == 0x01ee &&
		    mock.requests[i].index == 0x0001)
			ee01_count++;
		if (mock.requests[i].request == UB320I_REQ_GPIO_UPDATE)
			gpio_count++;
	}
	assert(cap_count == 10);
	assert(ee01_count == 15);
	assert(gpio_count == 10);
	assert(mock.request_count == 77);
	assert(mock.delay_total_ms == 980);
}

static void test_first_helper_success_skips_recovery(void)
{
	struct mock_startup mock = {
		/* First helper's EE:01 succeeds on its tenth attempt. */
		.fail_ee01_before_success = 9,
	};
	struct ub320i_transport_io io = make_io(&mock);
	struct ub320i_startup_report report;
	unsigned int i;

	assert(ub320i_transport_run_startup(&io,
		UB320I_STARTUP_DEVICE_TYPE_11, 0, &report) == 0);
	assert(report.capability_supported == 0);
	assert(report.capability_attempts == 10);
	assert(report.helper_invocations == 1);
	assert(report.helper_results[0] == 0);
	assert(report.recovery_path_used == 0);
	assert(mock.ee01_attempts == 10);
	assert(mock.request_count == 67);
	assert(mock.delay_total_ms == 530);

	for (i = 0; i < mock.request_count; i++) {
		assert(!(mock.requests[i].request == UB320I_REQ_GPIO_UPDATE &&
			 mock.requests[i].value == 0x0400));
	}
}

static void test_type16_skips_type11_gpio_pulse(void)
{
	struct mock_startup mock = { 0 };
	struct ub320i_transport_io io = make_io(&mock);
	struct ub320i_startup_report report;
	unsigned int i;

	assert(ub320i_transport_run_startup(&io,
		UB320I_STARTUP_DEVICE_TYPE_16, 0, &report) == 0);
	assert(report.helper_invocations == 1);
	assert(report.recovery_path_used == 0);
	assert(mock.request_count == 55);

	for (i = 0; i < mock.request_count; i++) {
		assert(!(mock.requests[i].request == UB320I_REQ_GPIO_UPDATE &&
			 (mock.requests[i].value == 0x10ff ||
			  mock.requests[i].value == 0x1000)));
	}
}

static void test_state_flag_failure_recovery(void)
{
	struct mock_startup mock = {
		/* Fail the first EE:01 operation in both helper invocations. */
		.fail_ee01_before_success = 100,
	};
	struct ub320i_transport_io io = make_io(&mock);
	struct ub320i_startup_report report;
	unsigned int gpio_0808 = 0;

	assert(ub320i_transport_run_startup(
		&io, UB320I_STARTUP_DEVICE_TYPE_11,
		UB320I_STARTUP_STATE_BIT_A | UB320I_STARTUP_STATE_BIT_B,
		&report) == -EREMOTEIO);
	assert(report.helper_invocations == 2);
	assert(report.recovery_path_used == 1);

	for (unsigned int i = 0; i < mock.request_count; i++) {
		if (mock.requests[i].request == UB320I_REQ_GPIO_UPDATE &&
		    mock.requests[i].value == 0x0808)
			gpio_0808++;
	}
	assert(gpio_0808 == 2);
	assert(mock.delays[mock.delay_count - 1] == 1000);
}

static void test_dynamic_parameter_sequence(void)
{
	static const ub320i_transport_u8 high_bytes[16] = {
		0x86, 0xb1, 0x90, 0x80, 0x2c, 0x5d, 0x7d, 0x40,
		0x7a, 0x54, 0xe2, 0x92, 0x7a, 0x31, 0x3b, 0x39,
	};
	static const ub320i_transport_u16 expected[20] = {
		0x8600, 0xb110, 0x9008, 0x8018,
		0x2c04, 0x5d14, 0x7d0c, 0x401c,
		0x7a02, 0x5412, 0xe20a, 0x921a,
		0x7a06, 0x3116, 0x3b0e, 0x391e,
		0x391e, 0x391e, 0x391e, 0x391e,
	};
	struct mock_startup mock = { 0 };
	struct ub320i_transport_io io = make_io(&mock);
	unsigned int i;

	assert(ub320i_transport_parameter_initialize(&io, high_bytes, 0x39) == 0);
	assert(mock.request_count == 20);
	assert(mock.delay_count == 1);
	assert(mock.delays[0] == 30);

	for (i = 0; i < 20; i++) {
		assert(mock.requests[i].request == UB320I_REQ_PARAMETER_WRITE);
		assert(mock.requests[i].value == expected[i]);
		assert(mock.requests[i].index == 0);
		assert(mock.requests[i].length == 1);
	}
}


/*
 * The capture also has 0x13=FFFF during the active stream and 0x13=00FF in
 * the teardown cluster. Verify only their exact wire encoding; their device
 * side roles are not known and these values are not used by any caller.
 */
static void test_observed_later_parameter_values_are_wire_only(void)
{
	struct mock_startup mock = { 0 };
	struct ub320i_transport_io io = make_io(&mock);

	assert(ub320i_transport_parameter_write(&io, 0xffff) == 0);
	assert(ub320i_transport_parameter_write(&io, 0x00ff) == 0);

	assert(mock.request_count == 2);
	assert(mock.delay_count == 0);

	assert(mock.requests[0].request == UB320I_REQ_PARAMETER_WRITE);
	assert(mock.requests[0].value == 0xffff);
	assert(mock.requests[0].index == 0);
	assert(mock.requests[0].length == 1);

	assert(mock.requests[1].request == UB320I_REQ_PARAMETER_WRITE);
	assert(mock.requests[1].value == 0x00ff);
	assert(mock.requests[1].index == 0);
	assert(mock.requests[1].length == 1);
}

int main(void)
{
	test_capability_probe_success_after_retries();
	test_secondary_helper_sequence();
	test_secondary_helper_aborts_after_failed_operation();
	test_startup_fallback_and_second_helper();
	test_first_helper_success_skips_recovery();
	test_type16_skips_type11_gpio_pulse();
	test_state_flag_failure_recovery();
	test_dynamic_parameter_sequence();
	test_observed_later_parameter_values_are_wire_only();

	puts("UB320-i startup state-machine tests: PASS");
	return 0;
}
