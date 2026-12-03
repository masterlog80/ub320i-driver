/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_transport.h"
#include "../kernel/ub320i_startup.h"
#include "../kernel/ub320i_tuner.h"
#include "../kernel/ub320i_callback_predicate.h"

#define MOCK_MAX_REQUESTS 64

struct mock_transport {
	struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
	unsigned int request_count;
	unsigned int delay_count;
	unsigned int delay_total_ms;
	unsigned int fail_all_status;
	unsigned int fail_status_remaining;
	unsigned int short_read_remaining;
	unsigned int read_data_override;
	ub320i_transport_u8 read_data_value;
	ub320i_transport_u8 gpio_readback;
	ub320i_transport_u8 config_response[UB320I_DEVICE_CONFIG_SIZE];
	unsigned int config_response_override;
	unsigned int config_short_response;
	unsigned int parameter_fail_at;
	unsigned int parameter_short_at;
	/* When nonzero, every control_in() call returns this (negative) errno. */
	int return_error;
};

static int mock_control_in(void *context,
			   const struct ub320i_control_request *request,
			   ub320i_transport_u8 *response,
			   ub320i_transport_u16 response_capacity)
{
	struct mock_transport *mock = context;
	ub320i_transport_u8 status = 0x01;

	assert(mock != NULL);
	assert(request != NULL);
	assert(response != NULL);
	assert(request->length <= response_capacity);
	assert(mock->request_count < MOCK_MAX_REQUESTS);

	mock->requests[mock->request_count++] = *request;

	if (mock->return_error)
		return mock->return_error;

	if (request->request == UB320I_REQ_DEVICE_CONFIG_READ) {
		if (mock->config_response_override)
			memcpy(response, mock->config_response,
			       UB320I_DEVICE_CONFIG_SIZE);
		else
			for (ub320i_transport_u16 i = 0;
			     i < UB320I_DEVICE_CONFIG_SIZE; i++)
				response[i] = (ub320i_transport_u8)i;
		if (mock->config_short_response)
			return UB320I_DEVICE_CONFIG_SIZE - 1u;
		return UB320I_DEVICE_CONFIG_SIZE;
	}

	if (request->request == UB320I_REQ_GPIO_UPDATE) {
		response[0] = mock->gpio_readback;
		return 1;
	}

	if (mock->fail_all_status || mock->fail_status_remaining) {
		status = 0x00;
		if (mock->fail_status_remaining)
			mock->fail_status_remaining--;
	}

	if (request->request == UB320I_REQ_PARAMETER_WRITE) {
		if (mock->parameter_fail_at == mock->request_count)
			status = 0x00;
		response[0] = status;
		if (mock->parameter_short_at == mock->request_count)
			return 0;
		return 1;
	}

	response[0] = status;
	for (ub320i_transport_u16 i = 1; i < request->length; i++)
		response[i] = (ub320i_transport_u8)(
			(request->value >> 8) + (i - 1u));
	if (request->request == UB320I_REQ_I2C_READ &&
	    request->length > 1 && mock->read_data_override)
		response[1] = mock->read_data_value;

	if (request->request == UB320I_REQ_I2C_READ &&
	    mock->short_read_remaining) {
		mock->short_read_remaining--;
		return request->length - 1;
	}

	return request->length;
}

static void mock_delay_ms(void *context, unsigned int milliseconds)
{
	struct mock_transport *mock = context;

	assert(mock != NULL);
	mock->delay_count++;
	mock->delay_total_ms += milliseconds;
}

static struct ub320i_transport_io mock_io(struct mock_transport *mock)
{
	const struct ub320i_transport_io io = {
		.context = mock,
		.control_in = mock_control_in,
		.delay_ms = mock_delay_ms,
	};

	return io;
}

static void test_secondary_startup_reuses_tuner_init_sequence(void)
{
	struct mock_transport mock = { 0 };
	struct ub320i_transport_io io = mock_io(&mock);
	unsigned int i;
	const unsigned int c0_base = 19u;

	assert(ub320i_transport_secondary_startup_helper(&io) == 0);
	assert(mock.request_count == 19u + UB320I_TUNER_INIT_REGISTER_COUNT * 3u);
	assert(mock.delay_count == 2u);
	assert(mock.delay_total_ms == 20u);

	for (i = 0; i < UB320I_TUNER_INIT_REGISTER_COUNT; i++) {
		const struct ub320i_tuner_init_register *entry =
			&ub320i_tuner_init_registers[i];
		const unsigned int base = c0_base + i * 3u;

		assert(mock.requests[base].request == UB320I_REQ_I2C_WRITE_NO_STOP);
		assert(mock.requests[base].value == 0x02ee);
		assert(mock.requests[base].index == 0x0001);
		assert(mock.requests[base + 1u].value ==
		       (((ub320i_transport_u16)entry->reg << 8) | 0x00c0));
		assert(mock.requests[base + 1u].index == entry->value);
		assert(mock.requests[base + 2u].request == UB320I_REQ_I2C_WRITE);
		assert(mock.requests[base + 2u].value == 0x02ee);
		assert(mock.requests[base + 2u].index == 0x0000);
	}
}

static void test_device_config_read(void)
{
        struct mock_transport mock = {
                .config_response_override = 1,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 config[UB320I_DEVICE_CONFIG_SIZE];
        unsigned int i;

        for (i = 0; i < UB320I_DEVICE_CONFIG_SIZE; i++)
                mock.config_response[i] = (ub320i_transport_u8)(0xa0u + i);
        memset(config, 0x5a, sizeof(config));

        assert(ub320i_transport_read_device_config(&io, config) == 0);
        assert(memcmp(config, mock.config_response, sizeof(config)) == 0);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == UB320I_REQ_DEVICE_CONFIG_READ);
        assert(mock.requests[0].value == 0);
        assert(mock.requests[0].index == 0);
        assert(mock.requests[0].length == UB320I_DEVICE_CONFIG_SIZE);
        assert(mock.delay_count == 0);

        memset(&mock, 0, sizeof(mock));
        mock.config_short_response = 1;
        io = mock_io(&mock);
        memset(config, 0x5a, sizeof(config));
        assert(ub320i_transport_read_device_config(&io, config) ==
               -EREMOTEIO);
        for (i = 0; i < sizeof(config); i++)
                assert(config[i] == 0x5a);
        assert(mock.request_count == 1);
        assert(mock.delay_count == 0);
}

static void test_parameter_initialize_matches_capture(void)
{
	static const ub320i_crypto_u8 captured_mixed_seed[16] = {
		0x61, 0x8d, 0x09, 0x01, 0x34, 0xba, 0xbe, 0x02,
		0x5e, 0x2a, 0x47, 0x49, 0x5e, 0x8c, 0xdc, 0x9c,
	};
	static const ub320i_u16 captured_values[20] = {
		0x8600, 0xb110, 0x9008, 0x8018,
		0x2c04, 0x5d14, 0x7d0c, 0x401c,
		0x7a02, 0x5412, 0xe20a, 0x921a,
		0x7a06, 0x3116, 0x3b0e, 0x391e,
		0x391e, 0x391e, 0x391e, 0x391e,
	};
	ub320i_crypto_u8 high_bytes[UB320I_CRYPTO_PARAMETER_COUNT];
	struct mock_transport mock = { 0 };
	struct ub320i_transport_io io = mock_io(&mock);
	unsigned int i;

	assert(ub320i_crypto_seed_to_parameter_high_bytes(
		       captured_mixed_seed, high_bytes) == 0);

	assert(ub320i_transport_parameter_initialize(
		       &io, high_bytes,
		       high_bytes[UB320I_CRYPTO_PARAMETER_COUNT - 1u]) == 0);
	assert(mock.request_count == 20);
	assert(mock.delay_count == 1);
	assert(mock.delay_total_ms == 30);
	for (i = 0; i < 20; i++) {
		assert(mock.requests[i].request == UB320I_REQ_PARAMETER_WRITE);
		assert(mock.requests[i].value == captured_values[i]);
		assert(mock.requests[i].index == 0);
		assert(mock.requests[i].length == 1);
	}

	/* A transient status failure retries only that parameter. */
	memset(&mock, 0, sizeof(mock));
	io = mock_io(&mock);
	mock.parameter_fail_at = 6;
	assert(ub320i_transport_parameter_initialize(
		       &io, high_bytes,
		       high_bytes[UB320I_CRYPTO_PARAMETER_COUNT - 1u]) == 0);
	assert(mock.request_count == 21);
	assert(mock.requests[5].value == captured_values[5]);
	assert(mock.requests[6].value == captured_values[5]);
	assert(mock.requests[7].value == captured_values[6]);
	assert(mock.delay_count == 2);
	assert(mock.delay_total_ms == 40);

	/* A short transfer also retries the same parameter. */
	memset(&mock, 0, sizeof(mock));
	io = mock_io(&mock);
	mock.parameter_short_at = 6;
	assert(ub320i_transport_parameter_initialize(
		       &io, high_bytes,
		       high_bytes[UB320I_CRYPTO_PARAMETER_COUNT - 1u]) == 0);
	assert(mock.request_count == 21);
	assert(mock.requests[5].value == captured_values[5]);
	assert(mock.requests[6].value == captured_values[5]);
	assert(mock.delay_count == 2);
	assert(mock.delay_total_ms == 40);

	/* A permanently bad status stops after the configured retry budget. */
	memset(&mock, 0, sizeof(mock));
	io = mock_io(&mock);
	mock.fail_all_status = 1;
	assert(ub320i_transport_parameter_initialize(
		       &io, high_bytes,
		       high_bytes[UB320I_CRYPTO_PARAMETER_COUNT - 1u]) ==
	       -EREMOTEIO);
	assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
	assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS);
	assert(mock.delay_total_ms ==
	       30u + (UB320I_RETRY_MAX_ATTEMPTS - 1u) *
	       UB320I_RETRY_DELAY_MS);

	memset(&mock, 0, sizeof(mock));
	io = mock_io(&mock);
	assert(ub320i_transport_parameter_initialize(&io, NULL, 0) == -EINVAL);
	assert(mock.request_count == 0);
}

static void test_gpio_raw_readback(void)
{
	struct mock_transport mock = { .gpio_readback = 0xf7 };
	struct ub320i_transport_io io = mock_io(&mock);
	ub320i_transport_u8 readback = 0;

	assert(ub320i_transport_gpio_update(&io, 0xff, 0x10,
					     &readback) == 0);
	assert(readback == 0xf7);
	assert(mock.request_count == 1);
	assert(mock.delay_count == 0);
	assert(mock.requests[0].request == UB320I_REQ_GPIO_UPDATE);
	assert(mock.requests[0].value == 0x10ff);
	assert(mock.requests[0].index == 0);
	assert(mock.requests[0].length == 1);
}

static void test_callback_predicate_channel_zero_read(void)
{
        struct mock_transport mock = {
                .read_data_override = 1,
                .read_data_value = 0x0a,
        };
        struct ub320i_transport_io io = mock_io(&mock);

        assert(ub320i_transport_callback_predicate(&io, 0) == 1);
        assert(mock.request_count == 1);
        assert(mock.delay_count == 0);
        assert(mock.requests[0].request == UB320I_REQ_I2C_READ);
        assert(mock.requests[0].value == 0x32ee);
        assert(mock.requests[0].index == 0);
        assert(mock.requests[0].length == 2);
}

static void test_callback_predicate_false_and_nonzero_channel(void)
{
        struct mock_transport mock = {
                .read_data_override = 1,
                .read_data_value = 0x08,
        };
        struct ub320i_transport_io io = mock_io(&mock);

        assert(ub320i_transport_callback_predicate(&io, 0) == 0);
        assert(mock.request_count == 1);

        memset(&mock, 0, sizeof(mock));
        io = mock_io(&mock);
        assert(ub320i_transport_callback_predicate(&io, 1) == 0);
        assert(mock.request_count == 0);
        assert(mock.delay_count == 0);
}

static void test_callback_predicate_read_exhaustion_returns_false(void)
{
        struct mock_transport mock = { .fail_all_status = 1 };
        struct ub320i_transport_io io = mock_io(&mock);

        assert(ub320i_transport_callback_predicate(&io, 0) == 0);
        assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1);
        assert(mock.delay_total_ms ==
               (UB320I_RETRY_MAX_ATTEMPTS - 1) * UB320I_RETRY_DELAY_MS);
}

static void test_i2c_retry_success_on_fifth_attempt(void)
{
	struct mock_transport mock = { .fail_status_remaining = 4 };
	struct ub320i_transport_io io = mock_io(&mock);
	const ub320i_transport_u8 data[] = { 0x01 };

	assert(ub320i_transport_i2c_write(&io, UB320I_REQ_I2C_WRITE,
					  0xee, 0x05, data, 1) == 0);
	assert(mock.request_count == 5);
	assert(mock.delay_count == 4);
	assert(mock.delay_total_ms == 4 * UB320I_RETRY_DELAY_MS);

	for (unsigned int i = 0; i < mock.request_count; i++) {
		assert(mock.requests[i].request == UB320I_REQ_I2C_WRITE);
		assert(mock.requests[i].value == 0x05ee);
		assert(mock.requests[i].index == 0x0001);
		assert(mock.requests[i].length == 2);
	}
}

static void test_i2c_read_retry_success_on_fifth_attempt(void)
{
        struct mock_transport mock = { .fail_status_remaining = 4 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 value = 0xee;

        assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
                                         &value, 1) == 0);
        assert(value == 0x32);
        assert(mock.request_count == 5);
        assert(mock.delay_count == 4);
        assert(mock.delay_total_ms == 4 * UB320I_RETRY_DELAY_MS);

        for (unsigned int i = 0; i < mock.request_count; i++) {
                assert(mock.requests[i].request == UB320I_REQ_I2C_READ);
                assert(mock.requests[i].value == 0x32ee);
                assert(mock.requests[i].index == 0);
                assert(mock.requests[i].length == 2);
        }
}

static void test_i2c_read_retry_exhaustion_preserves_output(void)
{
        struct mock_transport mock = { .fail_all_status = 1 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 value = 0xa5;

        assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
                                         &value, 1) == -EREMOTEIO);
        assert(value == 0xa5);
        assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1);
        assert(mock.delay_total_ms ==
               (UB320I_RETRY_MAX_ATTEMPTS - 1) * UB320I_RETRY_DELAY_MS);
}

static void test_i2c_read_retries_short_response(void)
{
        struct mock_transport mock = { .short_read_remaining = 1 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 value = 0xee;

        assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
                                         &value, 1) == 0);
        assert(value == 0x32);
        assert(mock.request_count == 2);
        assert(mock.delay_count == 1);
        assert(mock.delay_total_ms == UB320I_RETRY_DELAY_MS);
}

static void test_i2c_read_two_byte_result_and_validation(void)
{
        struct mock_transport mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 data[2] = { 0xaa, 0xbb };

        assert(ub320i_transport_i2c_read_retry(&io, 0x5a, 0x09, 0,
                                         data, 2) == 0);
        assert(data[0] == 0x09);
        assert(data[1] == 0x0a);
        assert(mock.requests[0].value == 0x095a);
        assert(mock.requests[0].length == 3);

        assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
                                         data, 0) == -EINVAL);
        assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
                                         data, 3) == -EINVAL);
        assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
                                         NULL, 1) == -EINVAL);
        assert(mock.request_count == 1);
}

static void test_i2c_retry_exhaustion(void)
{
	struct mock_transport mock = { .fail_all_status = 1 };
	struct ub320i_transport_io io = mock_io(&mock);
	const ub320i_transport_u8 data[] = { 0x01 };

	assert(ub320i_transport_i2c_write(&io, UB320I_REQ_I2C_WRITE,
					  0xee, 0x05, data, 1) == -EREMOTEIO);
	assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
	assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1);
	assert(mock.delay_total_ms ==
	       (UB320I_RETRY_MAX_ATTEMPTS - 1) * UB320I_RETRY_DELAY_MS);
}

static void test_gated_write_sequence(void)
{
	struct mock_transport mock = { 0 };
	struct ub320i_transport_io io = mock_io(&mock);
	const ub320i_transport_u8 data[] = { 0x73 };

	assert(ub320i_transport_i2c_write_gated(&io, 0xc0, 0x06,
						data, 1) == 0);
	assert(mock.request_count == 3);
	assert(mock.delay_count == 0);

	/* Gate open: 0x14, EE:02=01, no STOP. */
	assert(mock.requests[0].request == UB320I_REQ_I2C_WRITE_NO_STOP);
	assert(mock.requests[0].value == 0x02ee);
	assert(mock.requests[0].index == 0x0001);
	assert(mock.requests[0].length == 2);

	/* Target register write: 0x03, C0:06=73. */
	assert(mock.requests[1].request == UB320I_REQ_I2C_WRITE);
	assert(mock.requests[1].value == 0x06c0);
	assert(mock.requests[1].index == 0x0073);
	assert(mock.requests[1].length == 2);

	/* Gate close: 0x03, EE:02=00. */
	assert(mock.requests[2].request == UB320I_REQ_I2C_WRITE);
	assert(mock.requests[2].value == 0x02ee);
	assert(mock.requests[2].index == 0x0000);
	assert(mock.requests[2].length == 2);
}

struct fail_target_mock {
	struct mock_transport base;
};

static int mock_control_in_fail_target(void *context,
				       const struct ub320i_control_request *request,
				       ub320i_transport_u8 *response,
				       ub320i_transport_u16 response_capacity)
{
	struct fail_target_mock *mock = context;

	assert(request->length <= response_capacity);
	assert(mock->base.request_count < MOCK_MAX_REQUESTS);
	mock->base.requests[mock->base.request_count++] = *request;

	if (request->request == UB320I_REQ_I2C_WRITE &&
	    (request->value & 0xffu) == 0xc0) {
		response[0] = 0x00;
		if (request->length > 1)
			response[1] = 0;
		return request->length;
	}

	response[0] = 0x01;
	if (request->length > 1)
		response[1] = (ub320i_transport_u8)(request->value >> 8);
	return request->length;
}

static void test_gated_write_rejects_invalid_data_before_open(void)
{
	struct mock_transport mock = { 0 };
	struct ub320i_transport_io io = mock_io(&mock);
	const ub320i_transport_u8 data[] = { 0x73, 0x74, 0x75 };

	assert(ub320i_transport_i2c_write_gated(&io, 0xc0, 0x06,
						NULL, 1) == -EINVAL);
	assert(ub320i_transport_i2c_write_gated(&io, 0xc0, 0x06,
						data, 3) == -EINVAL);
	assert(mock.request_count == 0);
}

static void test_gate_close_is_attempted_after_target_failure(void)
{
	struct fail_target_mock mock = { 0 };
	const struct ub320i_transport_io io = {
		.context = &mock,
		.control_in = mock_control_in_fail_target,
		.delay_ms = mock_delay_ms,
	};
	const ub320i_transport_u8 data[] = { 0x73 };

	assert(ub320i_transport_i2c_write_gated(&io, 0xc0, 0x06,
						data, 1) == -EREMOTEIO);
	assert(mock.base.request_count == 12);
	assert(mock.base.requests[0].request == UB320I_REQ_I2C_WRITE_NO_STOP);
	assert(mock.base.requests[1].value == 0x06c0);
	assert(mock.base.requests[11].request == UB320I_REQ_I2C_WRITE);
	assert(mock.base.requests[11].value == 0x02ee);
	assert(mock.base.requests[11].index == 0x0000);
	assert(mock.base.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1);
}


struct fail_gate_close_mock {
        struct mock_transport base;
};

static int mock_control_in_fail_gate_close(
                void *context,
                const struct ub320i_control_request *request,
                ub320i_transport_u8 *response,
                ub320i_transport_u16 response_capacity)
{
        struct fail_gate_close_mock *mock = context;

        if (request->request == UB320I_REQ_I2C_WRITE &&
            request->value == 0x02ee && request->index == 0) {
                assert(request->length <= response_capacity);
                assert(mock->base.request_count < MOCK_MAX_REQUESTS);
                mock->base.requests[mock->base.request_count++] = *request;
                response[0] = 0x00;
                if (request->length > 1)
                        response[1] = 0;
                return request->length;
        }

        return mock_control_in(&mock->base, request, response,
                               response_capacity);
}

static void test_gate_close_failure_is_reported_after_successful_target_write(void)
{
        struct fail_gate_close_mock mock = { 0 };
        const struct ub320i_transport_io io = {
                .context = &mock,
                .control_in = mock_control_in_fail_gate_close,
                .delay_ms = mock_delay_ms,
        };
        const ub320i_transport_u8 data[] = { 0x73 };

        assert(ub320i_transport_i2c_write_gated(
                       &io, 0xc0, 0x06, data, 1) == -EREMOTEIO);
        assert(mock.base.request_count == 2u + UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.base.requests[0].request ==
               UB320I_REQ_I2C_WRITE_NO_STOP);
        assert(mock.base.requests[1].request == UB320I_REQ_I2C_WRITE);
        assert(mock.base.requests[1].value == 0x06c0);
        assert(mock.base.requests[2].value == 0x02ee);
        assert(mock.base.requests[mock.base.request_count - 1u].index == 0);
        assert(mock.base.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1u);
        assert(mock.base.delay_total_ms ==
               (UB320I_RETRY_MAX_ATTEMPTS - 1u) * UB320I_RETRY_DELAY_MS);
}


static void test_gated_write_stops_when_gate_open_fails(void)
{
        struct mock_transport mock = { .fail_all_status = 1 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u8 data[] = { 0x73 };
        unsigned int i;

        assert(ub320i_transport_i2c_write_gated(
                       &io, 0xc0, 0x06, data, 1) == -EREMOTEIO);
        assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1u);
        for (i = 0; i < mock.request_count; i++) {
                assert(mock.requests[i].request ==
                       UB320I_REQ_I2C_WRITE_NO_STOP);
                assert(mock.requests[i].value == 0x02ee);
                assert(mock.requests[i].index == 0x0001);
        }
}

/*
 * A removed device (-ENODEV/-ESHUTDOWN) cannot recover, so retry loops must
 * give up on the first attempt without sleeping. Any other errno keeps the
 * full retry budget.
 */
static void test_device_gone_stops_retries_for_error(int err)
{
	const ub320i_transport_u8 data[] = { 0x01 };
	ub320i_transport_u8 value = 0xa5;
	struct ub320i_startup_report report;

	{
		struct mock_transport mock = { .return_error = err };
		struct ub320i_transport_io io = mock_io(&mock);

		assert(ub320i_transport_i2c_write(&io, UB320I_REQ_I2C_WRITE,
						  0xee, 0x05, data, 1) == err);
		assert(mock.request_count == 1);
		assert(mock.delay_count == 0);
	}
	{
		struct mock_transport mock = { .return_error = err };
		struct ub320i_transport_io io = mock_io(&mock);

		assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
						       &value, 1) == err);
		assert(value == 0xa5);
		assert(mock.request_count == 1);
		assert(mock.delay_count == 0);
	}
	{
		struct mock_transport mock = { .return_error = err };
		struct ub320i_transport_io io = mock_io(&mock);

		assert(ub320i_transport_parameter_write(&io, 0x391e) == err);
		assert(mock.request_count == 1);
		assert(mock.delay_count == 0);
	}
	{
		struct mock_transport mock = { .return_error = err };
		struct ub320i_transport_io io = mock_io(&mock);

		/* Device removal is not a "capability absent" result. */
		assert(ub320i_transport_capability_probe(&io, &report) == err);
		assert(report.capability_supported == 0);
		assert(report.capability_attempts == 1);
		assert(mock.request_count == 1);
		assert(mock.delay_count == 0);
	}
}

static void test_device_gone_stops_retries(void)
{
	test_device_gone_stops_retries_for_error(-ENODEV);
	test_device_gone_stops_retries_for_error(-ESHUTDOWN);
}

static void test_other_errors_keep_full_retry_budget(void)
{
	const ub320i_transport_u8 data[] = { 0x01 };
	ub320i_transport_u8 value = 0;
	struct ub320i_startup_report report;
	const int errors[] = { -EIO, -ETIMEDOUT, -EPIPE };
	unsigned int i;

	for (i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
		struct mock_transport mock = { .return_error = errors[i] };
		struct ub320i_transport_io io = mock_io(&mock);

		assert(ub320i_transport_i2c_write(&io, UB320I_REQ_I2C_WRITE,
						  0xee, 0x05, data, 1) == errors[i]);
		assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
		assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1);

		memset(&mock, 0, sizeof(mock));
		mock.return_error = errors[i];
		assert(ub320i_transport_i2c_read_retry(&io, 0xee, 0x32, 0,
						       &value, 1) == errors[i]);
		assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);

		memset(&mock, 0, sizeof(mock));
		mock.return_error = errors[i];
		assert(ub320i_transport_parameter_write(&io, 0x391e) == errors[i]);
		assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);

		/* Non-fatal transport errors still mean "capability absent". */
		memset(&mock, 0, sizeof(mock));
		mock.return_error = errors[i];
		assert(ub320i_transport_capability_probe(&io, &report) == 0);
		assert(report.capability_supported == 0);
		assert(report.capability_attempts == UB320I_RETRY_MAX_ATTEMPTS);
		assert(report.capability_last_error == errors[i]);
	}
}

/*
 * Post-start arming is exactly three captured 0x13 writes with wValue 0xFFFF
 * (wIndex 0, wLength 1), 16 ms apart.
 */
static void test_stream_arm_sends_three_captured_requests(void)
{
	struct mock_transport mock = { 0 };
	struct ub320i_transport_io io = mock_io(&mock);
	unsigned int i;

	assert(ub320i_transport_stream_arm(&io) == 0);
	assert(mock.request_count == 3);
	for (i = 0; i < 3; i++) {
		assert(mock.requests[i].request == 0x13);
		assert(mock.requests[i].value == 0xffffu);
		assert(mock.requests[i].index == 0);
		assert(mock.requests[i].length == 1);
	}
	assert(mock.delay_count == 2);
}

static void test_stream_arm_stops_on_failure(void)
{
	struct mock_transport mock = { .fail_all_status = 1 };
	struct ub320i_transport_io io = mock_io(&mock);

	/* A bad status byte is retried by the 0x13 helper, then reported. */
	assert(ub320i_transport_stream_arm(&io) == -EREMOTEIO);
	assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
	{
		struct mock_transport gone = { .return_error = -ENODEV };
		struct ub320i_transport_io io2 = mock_io(&gone);

		assert(ub320i_transport_stream_arm(&io2) == -ENODEV);
		assert(gone.request_count == 1 && gone.delay_count == 0);
	}
	assert(ub320i_transport_stream_arm(NULL) == -EINVAL);
}

int main(void)
{
	test_callback_predicate_channel_zero_read();
	test_callback_predicate_false_and_nonzero_channel();
	test_callback_predicate_read_exhaustion_returns_false();
	test_i2c_read_retry_success_on_fifth_attempt();
	test_i2c_read_retry_exhaustion_preserves_output();
	test_i2c_read_two_byte_result_and_validation();
	test_i2c_read_retries_short_response();
	test_secondary_startup_reuses_tuner_init_sequence();
	test_gpio_raw_readback();
	test_parameter_initialize_matches_capture();
	test_device_config_read();
	test_i2c_retry_success_on_fifth_attempt();
	test_i2c_retry_exhaustion();
	test_gated_write_sequence();
	test_gated_write_rejects_invalid_data_before_open();
	test_gate_close_is_attempted_after_target_failure();
	test_gate_close_failure_is_reported_after_successful_target_write();
	test_gated_write_stops_when_gate_open_fails();
	test_device_gone_stops_retries();
	test_other_errors_keep_full_retry_budget();
	test_stream_arm_sends_three_captured_requests();
	test_stream_arm_stops_on_failure();

	printf("UB320-i transport tests: PASS\n");
	return 0;
}
