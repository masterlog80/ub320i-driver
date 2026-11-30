// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * CPU-only UB320-i AES/seed known-answer test module.
 *
 * This module has no USB ID table, USB calls, hardware access, or dependency
 * on the tuner being connected. It uses synthetic published test inputs only.
 */
#include <crypto/aes.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/string.h>

#include "ub320i_crypto.h"

static int __init ub320i_crypto_kat_init(void)
{
	static const u8 aes_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 plaintext[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
		0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
	};
	static const u8 expected_ciphertext[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
		0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a,
	};
	static const u8 expected_round10[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x13, 0x11, 0x1d, 0x7f, 0xe3, 0x94, 0x4a, 0x17,
		0xf3, 0x07, 0xa7, 0x8b, 0x4d, 0x2b, 0x30, 0xc5,
	};
	static const u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 pc_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
		0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
	};
	static const u8 device_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
		0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
	};
	static const u8 expected_seed[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x4d, 0x0c, 0xbd, 0xfe, 0xc9, 0xb6, 0xd3, 0xaa,
		0x5e, 0x5b, 0x4a, 0xd2, 0x31, 0x01, 0x21, 0x14,
	};
	static const u8 expected_high[UB320I_CRYPTO_PARAMETER_COUNT] = {
		0xb2, 0x30, 0xbd, 0x7f, 0x93, 0x6d, 0xcb, 0x55,
		0x7a, 0xda, 0x52, 0x4b, 0x8c, 0x80, 0x84, 0x28,
	};
	static const u8 expected_low[UB320I_CRYPTO_PARAMETER_COUNT] = {
		0x00, 0x10, 0x08, 0x18, 0x04, 0x14, 0x0c, 0x1c,
		0x02, 0x12, 0x0a, 0x1a, 0x06, 0x16, 0x0e, 0x1e,
	};
	struct crypto_aes_ctx aes = { 0 };
	u8 round10[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 ciphertext[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 mixed_seed[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 high[UB320I_CRYPTO_PARAMETER_COUNT];
	unsigned int i;
	int ret;

	ret = ub320i_crypto_aes128_round10_key(aes_key, round10);
	if (ret)
		goto out_error;
	if (memcmp(round10, expected_round10, sizeof(expected_round10))) {
		ret = -EINVAL;
		goto out_error;
	}

	ret = aes_expandkey(&aes, aes_key, AES_KEYSIZE_128);
	if (ret)
		goto out_error;
	aes_encrypt(&aes, ciphertext, plaintext);
	memzero_explicit(&aes, sizeof(aes));
	if (memcmp(ciphertext, expected_ciphertext, sizeof(expected_ciphertext))) {
		ret = -EINVAL;
		goto out_error;
	}

	ret = ub320i_crypto_derive_mixed_seed(ap_key, pc_key, device_key,
					      mixed_seed);
	if (ret)
		goto out_error;
	if (memcmp(mixed_seed, expected_seed, sizeof(expected_seed))) {
		ret = -EINVAL;
		goto out_error;
	}

	ret = ub320i_crypto_seed_to_parameter_high_bytes(mixed_seed, high);
	if (ret)
		goto out_error;
	if (memcmp(high, expected_high, sizeof(expected_high))) {
		ret = -EINVAL;
		goto out_error;
	}

	for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
		if (ub320i_crypto_parameter_low_byte(i) != expected_low[i]) {
			ret = -EINVAL;
			goto out_error;
		}
	}

	memzero_explicit(round10, sizeof(round10));
	memzero_explicit(ciphertext, sizeof(ciphertext));
	memzero_explicit(mixed_seed, sizeof(mixed_seed));
	memzero_explicit(high, sizeof(high));
	pr_info("UB320-i crypto KAT: PASS (AES-128, round-10, mixed seed, 0x13 mapping)\n");
	return 0;

out_error:
	memzero_explicit(&aes, sizeof(aes));
	memzero_explicit(round10, sizeof(round10));
	memzero_explicit(ciphertext, sizeof(ciphertext));
	memzero_explicit(mixed_seed, sizeof(mixed_seed));
	memzero_explicit(high, sizeof(high));
	pr_err("UB320-i crypto KAT: FAIL (%d)\n", ret);
	return ret;
}

static void __exit ub320i_crypto_kat_exit(void)
{
	pr_info("UB320-i crypto KAT: unloaded\n");
}

module_init(ub320i_crypto_kat_init);
module_exit(ub320i_crypto_kat_exit);

MODULE_AUTHOR("masterlog80 / UB320-i Linux driver research");
MODULE_DESCRIPTION("CPU-only UB320-i AES and seed derivation known-answer tests");
MODULE_LICENSE("GPL");
