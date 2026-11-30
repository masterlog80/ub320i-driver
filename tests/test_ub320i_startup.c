/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_transport.h"

#define MOCK_MAX_REQUESTS 64

struct mock_startup {
	struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
	unsigned int request_count;
	unsigned int delay_count;
	unsigned int delay_total_ms;
	ub320i_transport_u8 fail_address;
	ub320i_transport_u8 fail_reg;
	unsigned int fail_target;
};

static int mock_control_in(void *context,
			   const struct ub320i_control_request *request,
			   ub320i_transport_u8 *response,
			   ub320i_transport_u16 response_capacity)
{
	struct mock_startup *mock = context;

	assert(request != NULL);
	assert(response != NULL);
	assert(request->length <= response_capacity);
	assert(mock->request_count < MOCK_MAX_REQUESTS);

	mock->requests[mock->request_count++] = *request;

	if (mock->fail_target &&
	    request->request == UB320I_REQ_I2C_WRITE &&
	    (request->value & 0xffu) == mock->fail_address &&
	    (request->value >> 8) == mock->fail_reg) {
		response[0] = 0x00;
		response[1] = 0;
		return request->length;
	}

	response[0] = 0x01;
	if (request->length > 1)
		response[1] = (ub320i_transport_u8)(request->value >> 8);
	return request->length;
}

static void mock_delay_ms(void *context, unsigned int milliseconds)
{
	struct mock_startup *mock = context;

	mock->delay_count++;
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

static void test_complete_helper_sequence(void)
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

	/* First group: 19 direct 0x03 writes to encoded address EE. */
	for (i = 0; i < 19; i++) {
		const struct ub320i_control_request *r = &mock.requests[pos++];

		assert(r->request == UB320I_REQ_I2C_WRITE);
		assert(r->value == ((ub320i_transport_u16)ee_regs[i] << 8 | 0xee));
		assert(r->index == ee_values[i]);
		assert(r->length == 2);
	}

	/* Second group: eight exact gate-open / target-write / gate-close triplets. */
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

static void test_first_group_failure_aborts_helper(void)
{
	struct mock_startup mock = {
		.fail_address = 0xee,
		.fail_reg = 0x06,
		.fail_target = 1,
	};
	struct ub320i_transport_io io = make_io(&mock);

	assert(ub320i_transport_secondary_startup_helper(&io) == -EREMOTEIO);

	/* First two writes, then ten failed attempts at EE:06; no later writes. */
	assert(mock.request_count == 2 + UB320I_RETRY_MAX_ATTEMPTS);
	assert(mock.requests[0].value == 0x01ee);
	assert(mock.requests[1].value == 0x05ee);
	assert(mock.requests[2].value == 0x06ee);
	assert(mock.requests[mock.request_count - 1].value == 0x06ee);
	assert(mock.delay_count == 1 + UB320I_RETRY_MAX_ATTEMPTS - 1);
	assert(mock.delay_total_ms == 10 + 9 * UB320I_RETRY_DELAY_MS);
}

int main(void)
{
	test_complete_helper_sequence();
	test_first_group_failure_aborts_helper();

	puts("UB320-i secondary startup helper tests: PASS");
	return 0;
}
