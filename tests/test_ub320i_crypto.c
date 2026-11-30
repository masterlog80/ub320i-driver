/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_crypto.h"

static void test_bit_reverse(void)
{
	unsigned int value;

	assert(ub320i_crypto_bitrev8(0x00) == 0x00);
	assert(ub320i_crypto_bitrev8(0x01) == 0x80);
	assert(ub320i_crypto_bitrev8(0x96) == 0x69);
	assert(ub320i_crypto_bitrev8(0xff) == 0xff);

	for (value = 0; value < 256; value++) {
		const ub320i_crypto_u8 reversed =
			ub320i_crypto_bitrev8((ub320i_crypto_u8)value);

		assert(ub320i_crypto_bitrev8(reversed) == value);
	}
}

static void test_device_info_key_layout(void)
{
	static const ub320i_crypto_u8 extension_611[8] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	};
	static const ub320i_crypto_u8 extension_5e3[2] = { 0x08, 0x09 };
	static const ub320i_crypto_u8 extension_5e5[2] = { 0x0a, 0x0b };
	static const ub320i_crypto_u8 expected[16] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0xef, 0x00, 0xee, 0xfb,
	};
	ub320i_crypto_u8 device_info[16];

	assert(ub320i_crypto_build_device_info_key(
		       extension_611, extension_5e3, extension_5e5,
		       device_info) == 0);
	assert(memcmp(device_info, expected, sizeof(expected)) == 0);
	assert(ub320i_crypto_build_device_info_key(
		       NULL, extension_5e3, extension_5e5, device_info) ==
	       -EINVAL);
	assert(ub320i_crypto_build_device_info_key(
		       extension_611, NULL, extension_5e5, device_info) ==
	       -EINVAL);
	assert(ub320i_crypto_build_device_info_key(
		       extension_611, extension_5e3, NULL, device_info) ==
	       -EINVAL);
	assert(ub320i_crypto_build_device_info_key(
		       extension_611, extension_5e3, extension_5e5, NULL) ==
	       -EINVAL);
}

static void test_device_info_from_captured_config(void)
{
        static const ub320i_crypto_u8 captured_config[
                UB320I_CRYPTO_DEVICE_CONFIG_SIZE] = {
                0x01, 0xae, 0x36, 0x1b, 0x80, 0xb3, 0x20, 0x4b,
                0x57, 0x6f, 0x72, 0x6c, 0x64, 0x20, 0x20, 0x20,
                0x20, 0x49, 0x53, 0x44, 0x42, 0x2d, 0x54, 0x20,
                0x55, 0x42, 0x33, 0x32, 0x30, 0x2d, 0x69, 0x20,
                0x20, 0x55, 0x42, 0x33, 0x32, 0x30, 0x2d, 0x69,
                0x20, 0x49, 0x52, 0x20, 0x20, 0x20, 0x20, 0x20,
                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                0x00, 0x06,
        };
        static const ub320i_crypto_u8 expected[16] = {
                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                0x1b, 0x80, 0xb3, 0x20, 0xef, 0x00, 0xee, 0xfb,
        };
        ub320i_crypto_u8 device_info[16];

        assert(ub320i_crypto_build_device_info_from_config(
                       captured_config, device_info) == 0);
        assert(memcmp(device_info, expected, sizeof(expected)) == 0);
        assert(ub320i_crypto_build_device_info_from_config(
                       NULL, device_info) == -EINVAL);
        assert(ub320i_crypto_build_device_info_from_config(
                       captured_config, NULL) == -EINVAL);

        {
                ub320i_crypto_u8 invalid[
                        UB320I_CRYPTO_DEVICE_CONFIG_SIZE];

                memcpy(invalid, captured_config, sizeof(invalid));
                memset(device_info, 0x5a, sizeof(device_info));
                invalid[0] = 0x00;
                assert(ub320i_crypto_build_device_info_from_config(
                               invalid, device_info) == -EREMOTEIO);
                for (unsigned int i = 0; i < sizeof(device_info); i++)
                        assert(device_info[i] == 0x5a);

                memcpy(invalid, captured_config, sizeof(invalid));
                invalid[1] ^= 0x01;
                assert(ub320i_crypto_build_device_info_from_config(
                               invalid, device_info) == -ENODEV);

                memcpy(invalid, captured_config, sizeof(invalid));
                invalid[5] ^= 0x01;
                assert(ub320i_crypto_build_device_info_from_config(
                               invalid, device_info) == -ENODEV);
        }
}

static void test_round10_key_mixing(void)
{
	static const ub320i_crypto_u8 ap_round10[16] = {
		0x13, 0x11, 0x1d, 0x7f, 0xe3, 0x94, 0x4a, 0x17,
		0xf3, 0x07, 0xa7, 0x8b, 0x4d, 0x2b, 0x30, 0xc5,
	};
	static const ub320i_crypto_u8 pc_round10[16] = {
		0xe6, 0x42, 0xa4, 0x55, 0xd5, 0x69, 0x65, 0x8e,
		0x84, 0x9d, 0xaa, 0x1b, 0xde, 0x49, 0xed, 0xf2,
	};
	static const ub320i_crypto_u8 device_round10[16] = {
		0x54, 0xb9, 0xfc, 0x2a, 0x11, 0xb9, 0x24, 0x05,
		0xe7, 0xb7, 0xf9, 0x2c, 0x06, 0x8d, 0x04, 0x5d,
	};
	static const ub320i_crypto_u8 expected_seed[16] = {
		0x4d, 0x0c, 0xbd, 0xfe, 0xc9, 0xb6, 0xd3, 0xaa,
		0x5e, 0x5b, 0x4a, 0xd2, 0x31, 0x01, 0x21, 0x14,
	};
	ub320i_crypto_u8 mixed_seed[16];

	ub320i_crypto_mix_round10_keys(ap_round10, pc_round10,
				       device_round10, mixed_seed);
	assert(memcmp(mixed_seed, expected_seed, sizeof(expected_seed)) == 0);
}

static void test_parameter_mapping(void)
{
	static const ub320i_crypto_u8 expected_high[16] = {
		0xb2, 0x30, 0xbd, 0x7f, 0x93, 0x6d, 0xcb, 0x55,
		0x7a, 0xda, 0x52, 0x4b, 0x8c, 0x80, 0x84, 0x28,
	};
	static const ub320i_crypto_u8 expected_low[16] = {
		0x00, 0x10, 0x08, 0x18, 0x04, 0x14, 0x0c, 0x1c,
		0x02, 0x12, 0x0a, 0x1a, 0x06, 0x16, 0x0e, 0x1e,
	};
	static const ub320i_crypto_u8 mixed_seed[16] = {
		0x4d, 0x0c, 0xbd, 0xfe, 0xc9, 0xb6, 0xd3, 0xaa,
		0x5e, 0x5b, 0x4a, 0xd2, 0x31, 0x01, 0x21, 0x14,
	};
	ub320i_crypto_u8 high[16];
	unsigned int i;

	assert(ub320i_crypto_seed_to_parameter_high_bytes(mixed_seed, high) == 0);
	assert(memcmp(high, expected_high, sizeof(expected_high)) == 0);
	assert(ub320i_crypto_seed_to_parameter_high_bytes(NULL, high) == -EINVAL);
	assert(ub320i_crypto_seed_to_parameter_high_bytes(mixed_seed, NULL) ==
	       -EINVAL);

	for (i = 0; i < 16; i++)
		assert(ub320i_crypto_parameter_low_byte(i) == expected_low[i]);
	assert(ub320i_crypto_parameter_low_byte(16) == 0);
}

int main(void)
{
	test_bit_reverse();
	test_device_info_key_layout();
	test_device_info_from_captured_config();
	test_round10_key_mixing();
	test_parameter_mapping();

	puts("UB320-i crypto derivation tests: PASS");
	return 0;
}
