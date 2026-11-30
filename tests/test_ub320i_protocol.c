/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_protocol.h"

static void expect_request(const struct ub320i_control_request *request,
			   const ub320i_u8 expected[8])
{
	ub320i_u8 actual[8];

	ub320i_serialize_request(request, actual);
	assert(memcmp(actual, expected, sizeof(actual)) == 0);
}

static void test_gpio_encoding(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 expected[] = {
		0xc0, 0x08, 0xff, 0x10, 0x00, 0x00, 0x01, 0x00
	};

	assert(ub320i_gpio_value_mask(0xff, 0x10) == 0x10ff);
	ub320i_build_gpio_request(&request, 0xff, 0x10);
	expect_request(&request, expected);
}

static void test_device_config_read_request(void)
{
        struct ub320i_control_request request;
        const ub320i_u8 expected[] = {
                0xc0, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x3a, 0x00
        };

        ub320i_build_device_config_read_request(&request);
        expect_request(&request, expected);
}

static void test_register_id_read(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 expected[] = {
		0xc0, 0x17, 0x02, 0x00, 0x00, 0x00, 0x03, 0x00
	};

	ub320i_build_register_read_request(&request, 0x02, 2);
	expect_request(&request, expected);
}

static void test_transform_state_read_request(void)
{
        struct ub320i_control_request request;
        const ub320i_u8 expected[] = {
                0xc0, 0x09, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00
        };

        ub320i_build_transform_state_read_request(&request);
        expect_request(&request, expected);
}

static void test_capability_i2c_read_request(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 expected[] = {
		0xc0, 0x02, 0x5a, 0x09, 0x00, 0x00, 0x02, 0x00
	};

	ub320i_build_i2c_read_request(&request, 0x5a, 0x09, 0, 1);
	expect_request(&request, expected);
}

static void test_parameter_write_request(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 expected[] = {
		0xc0, 0x13, 0x00, 0x86, 0x00, 0x00, 0x01, 0x00
	};

	ub320i_build_parameter_write_request(&request, 0x8600);
	expect_request(&request, expected);
}

static void test_i2c_read_status_prefix(void)
{
	const ub320i_u8 good[] = { 0x01, 0x11 };
	const ub320i_u8 mismatch[] = { 0x00, 0x11 };

	assert(ub320i_i2c_read_response_ok(good, sizeof(good), 1));
	assert(!ub320i_i2c_read_response_ok(mismatch, sizeof(mismatch), 1));
	assert(!ub320i_i2c_read_response_ok(good, 1, 1));
}

static void test_single_byte_i2c_write(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 data[] = { 0x01 };
	const ub320i_u8 expected[] = {
		0xc0, 0x03, 0xee, 0x02, 0x01, 0x00, 0x02, 0x00
	};

	assert(ub320i_build_i2c_write_request(&request, UB320I_REQ_I2C_WRITE,
					      0xee, 0x02, data, 1) == 0);
	expect_request(&request, expected);
}

static void test_two_byte_i2c_write_low_byte_first(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 data[] = { 0x34, 0x12 };
	const ub320i_u8 expected[] = {
		0xc0, 0x03, 0xc0, 0x09, 0x34, 0x12, 0x03, 0x00
	};

	assert(ub320i_build_i2c_write_request(&request, UB320I_REQ_I2C_WRITE,
					      0xc0, 0x09, data, 2) == 0);
	expect_request(&request, expected);
}

static void test_gate_open_no_stop_request(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 data[] = { 0x01 };
	const ub320i_u8 expected[] = {
		0xc0, 0x14, 0xee, 0x02, 0x01, 0x00, 0x02, 0x00
	};

	assert(ub320i_build_i2c_write_no_stop_request(&request, 0xee, 0x02,
						      data, 1) == 0);
	expect_request(&request, expected);
}

static void test_invalid_i2c_lengths_and_request(void)
{
	struct ub320i_control_request request;
	const ub320i_u8 data[] = { 0x01, 0x02, 0x03 };

	assert(ub320i_build_i2c_write_request(&request, UB320I_REQ_I2C_WRITE,
					      0xee, 0x02, data, 0) != 0);
	assert(ub320i_build_i2c_write_request(&request, UB320I_REQ_I2C_WRITE,
					      0xee, 0x02, data, 3) != 0);
	assert(ub320i_build_i2c_write_request(&request, UB320I_REQ_GPIO_UPDATE,
					      0xee, 0x02, data, 1) != 0);
	assert(ub320i_build_i2c_write_request(&request, UB320I_REQ_I2C_WRITE,
					      0xee, 0x02, NULL, 1) != 0);
}

static void test_i2c_write_status_prefix(void)
{
	const ub320i_u8 good[] = { 0x01, 0xa5 };
	const ub320i_u8 bad[] = { 0x00, 0xa5 };

	assert(ub320i_i2c_write_response_ok(good, sizeof(good), 1));
	assert(!ub320i_i2c_write_response_ok(bad, sizeof(bad), 1));
	assert(!ub320i_i2c_write_response_ok(good, 1, 1));
	assert(!ub320i_i2c_write_response_ok(good, sizeof(good), 0));
}

int main(void)
{
	test_gpio_encoding();
	test_register_id_read();
	test_device_config_read_request();
	test_transform_state_read_request();
	test_capability_i2c_read_request();
	test_parameter_write_request();
	test_i2c_read_status_prefix();
	test_single_byte_i2c_write();
	test_two_byte_i2c_write_low_byte_first();
	test_gate_open_no_stop_request();
	test_invalid_i2c_lengths_and_request();
	test_i2c_write_status_prefix();

	printf("UB320-i protocol tests: PASS\n");
	printf("retry policy constants: %u attempts, %u ms interval\n",
	       UB320I_RETRY_MAX_ATTEMPTS, UB320I_RETRY_DELAY_MS);
	return 0;
}
