/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CRYPTO_H
#define UB320I_CRYPTO_H

/*
 * Pure seed and parameter derivation helpers for the UB320-i type-0x11 path.
 *
 * The byte-reversal and round-key mixing helpers are host-testable. The
 * AES-128 wrapper uses the in-kernel AES implementation and is available
 * only to the kernel driver and the CPU-only crypto KAT module.
 */
#ifdef __KERNEL__
#include <crypto/aes.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_crypto_u8;
#else
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_crypto_u8;
#endif

#define UB320I_CRYPTO_AES128_KEY_SIZE 16u
#define UB320I_CRYPTO_PARAMETER_COUNT 16u
#define UB320I_CRYPTO_AES128_ROUNDS   10u
#define UB320I_CRYPTO_DEVICE_CONFIG_SIZE 58u
#define UB320I_EEPROM_STATUS_OK          0x01u
#define UB320I_EEPROM_MAGIC_HIGH         0xaeu
#define UB320I_EEPROM_MAGIC_LOW          0x36u
#define UB320I_EEPROM_VENDOR_ID_HIGH     0x1bu
#define UB320I_EEPROM_VENDOR_ID_LOW      0x80u
#define UB320I_EEPROM_PRODUCT_ID_HIGH    0xb3u
#define UB320I_EEPROM_PRODUCT_ID_LOW     0x20u

#define UB320I_CRYPTO_DEVICE_INFO_PREFIX_SIZE 12u
#define UB320I_CRYPTO_DEVICE_INFO_SUFFIX_SIZE 4u
#define UB320I_CRYPTO_CONFIG_EXT_5E3_OFFSET 3u
#define UB320I_CRYPTO_CONFIG_EXT_5E5_OFFSET 5u
#define UB320I_CRYPTO_CONFIG_EXT_611_OFFSET 49u

/*
 * Build the device-information AES input from the exact raw extension fields:
 * eight bytes at +0x611, two bytes at +0x5E3, two bytes at +0x5E5, then the
 * fixed suffix EF 00 EE FB. Inputs are byte arrays in captured memory order.
 */
static inline int
ub320i_crypto_build_device_info_key(
		const ub320i_crypto_u8 extension_611[8],
		const ub320i_crypto_u8 extension_5e3[2],
		const ub320i_crypto_u8 extension_5e5[2],
		ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE])
{
	static const ub320i_crypto_u8 suffix[UB320I_CRYPTO_DEVICE_INFO_SUFFIX_SIZE] = {
		0xef, 0x00, 0xee, 0xfb,
	};

	if (!extension_611 || !extension_5e3 || !extension_5e5 ||
	    !device_info)
		return -EINVAL;

	memcpy(device_info, extension_611, 8);
	memcpy(device_info + 8, extension_5e3, 2);
	memcpy(device_info + 10, extension_5e5, 2);
	memcpy(device_info + UB320I_CRYPTO_DEVICE_INFO_PREFIX_SIZE,
	       suffix, sizeof(suffix));
	return 0;
}

/*
 * Validate and extract the three device-extension fields from the captured
 * 58-byte status-prefixed EEPROM response. The 57-byte EEPROM payload starts
 * with magic AE 36, VID 1B80 and PID B320. Windows copies the complete response
 * at extension offset +0x5E0, so:
 *   +0x5E3 -> response[3..4]
 *   +0x5E5 -> response[5..6]
 *   +0x611 -> response[49..56]
 *
 * The 16-byte AES input remains extension[+0x611..+0x618],
 * extension[+0x5E3..+0x5E4], extension[+0x5E5..+0x5E6],
 * followed by EF 00 EE FB.
 */
static inline int
ub320i_crypto_build_device_info_from_config(
                const ub320i_crypto_u8 config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE])
{
        if (!config || !device_info)
                return -EINVAL;
        if (config[0] != UB320I_EEPROM_STATUS_OK)
                return -EREMOTEIO;
        if (config[1] != UB320I_EEPROM_MAGIC_HIGH ||
            config[2] != UB320I_EEPROM_MAGIC_LOW ||
            config[3] != UB320I_EEPROM_VENDOR_ID_HIGH ||
            config[4] != UB320I_EEPROM_VENDOR_ID_LOW ||
            config[5] != UB320I_EEPROM_PRODUCT_ID_HIGH ||
            config[6] != UB320I_EEPROM_PRODUCT_ID_LOW)
                return -ENODEV;

        return ub320i_crypto_build_device_info_key(
                        config + UB320I_CRYPTO_CONFIG_EXT_611_OFFSET,
                        config + UB320I_CRYPTO_CONFIG_EXT_5E3_OFFSET,
                        config + UB320I_CRYPTO_CONFIG_EXT_5E5_OFFSET,
                        device_info);
}

/*
 * Reverse all eight bits. The vendor code uses this mapping to encode both
 * the mixed-seed high bytes and the index low bytes of the 0x13 requests.
 */
static inline ub320i_crypto_u8
ub320i_crypto_bitrev8(ub320i_crypto_u8 value)
{
	value = (ub320i_crypto_u8)(((value & 0xf0u) >> 4) |
				   ((value & 0x0fu) << 4));
	value = (ub320i_crypto_u8)(((value & 0xccu) >> 2) |
				   ((value & 0x33u) << 2));
	value = (ub320i_crypto_u8)(((value & 0xaau) >> 1) |
				   ((value & 0x55u) << 1));
	return value;
}

/*
 * Mix the final AES-128 round keys of the AP key, PC/session key and device
 * information key. Addition wraps independently in each byte, matching the
 * vendor's 8-bit ADD instructions.
 */
static inline void
ub320i_crypto_mix_round10_keys(
		const ub320i_crypto_u8 ap_round10[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 pc_round10[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 device_round10[UB320I_CRYPTO_AES128_KEY_SIZE],
		ub320i_crypto_u8 mixed_seed[UB320I_CRYPTO_AES128_KEY_SIZE])
{
	unsigned int i;

	for (i = 0; i < UB320I_CRYPTO_AES128_KEY_SIZE; i++) {
		mixed_seed[i] = (ub320i_crypto_u8)(
			ap_round10[i] + pc_round10[i] + device_round10[i]);
	}
}

/*
 * The 16 high bytes of the type-0x11 0x13 parameter sequence are the bit-
 * reversed mixed-seed bytes. The final repeat byte is high_bytes[15].
 */
static inline int
ub320i_crypto_seed_to_parameter_high_bytes(
		const ub320i_crypto_u8 mixed_seed[UB320I_CRYPTO_AES128_KEY_SIZE],
		ub320i_crypto_u8 high_bytes[UB320I_CRYPTO_PARAMETER_COUNT])
{
	unsigned int i;

	if (!mixed_seed || !high_bytes)
		return -EINVAL;

	for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++)
		high_bytes[i] = ub320i_crypto_bitrev8(mixed_seed[i]);

	return 0;
}

/*
 * The first 16 low bytes are bit_reverse8(index * 8), where index is 0..15.
 * This produces 00 10 08 18 04 14 0c 1c 02 12 0a 1a 06 16 0e 1e.
 */
static inline ub320i_crypto_u8
ub320i_crypto_parameter_low_byte(unsigned int index)
{
	if (index >= UB320I_CRYPTO_PARAMETER_COUNT)
		return 0;

	return ub320i_crypto_bitrev8((ub320i_crypto_u8)(index << 3));
}

#ifdef __KERNEL__
/*
 * Expand one AES-128 key and extract round 10. Linux's generic AES key
 * schedule stores key_enc as CPU-endian u32 words holding the little-endian
 * interpretation of each four-byte group, so words 40..43 are serialized
 * explicitly (low byte first) to yield the 16-byte standard AES round-10 key
 * on any host byte order.
 */
static noinline int
ub320i_crypto_aes128_round10_key(
		const ub320i_crypto_u8 key[UB320I_CRYPTO_AES128_KEY_SIZE],
		ub320i_crypto_u8 round10_key[UB320I_CRYPTO_AES128_KEY_SIZE])
{
	struct crypto_aes_ctx aes;
	unsigned int i;
	int ret;

	if (!key || !round10_key)
		return -EINVAL;

	ret = aes_expandkey(&aes, key, AES_KEYSIZE_128);
	if (!ret) {
		for (i = 0; i < 4; i++) {
			const u32 word = aes.key_enc[40 + i];

			round10_key[4 * i + 0] = (ub320i_crypto_u8)(word & 0xffu);
			round10_key[4 * i + 1] = (ub320i_crypto_u8)((word >> 8) & 0xffu);
			round10_key[4 * i + 2] = (ub320i_crypto_u8)((word >> 16) & 0xffu);
			round10_key[4 * i + 3] = (ub320i_crypto_u8)((word >> 24) & 0xffu);
		}
	}

	memzero_explicit(&aes, sizeof(aes));
	return ret;
}

/*
 * Derive the mixed seed from the three input keys without retaining expanded
 * schedules. Callers should keep pc_key session-scoped and clear it after
 * deriving the stream state. This helper has no USB or hardware side effects.
 */
static inline int
ub320i_crypto_derive_mixed_seed(
		const ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 pc_key[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 device_key[UB320I_CRYPTO_AES128_KEY_SIZE],
		ub320i_crypto_u8 mixed_seed[UB320I_CRYPTO_AES128_KEY_SIZE])
{
	ub320i_crypto_u8 ap_round10[UB320I_CRYPTO_AES128_KEY_SIZE];
	ub320i_crypto_u8 pc_round10[UB320I_CRYPTO_AES128_KEY_SIZE];
	ub320i_crypto_u8 device_round10[UB320I_CRYPTO_AES128_KEY_SIZE];
	int ret;

	if (!ap_key || !pc_key || !device_key || !mixed_seed)
		return -EINVAL;

	ret = ub320i_crypto_aes128_round10_key(ap_key, ap_round10);
	if (ret)
		goto out;
	ret = ub320i_crypto_aes128_round10_key(pc_key, pc_round10);
	if (ret)
		goto out;
	ret = ub320i_crypto_aes128_round10_key(device_key, device_round10);
	if (ret)
		goto out;

	ub320i_crypto_mix_round10_keys(ap_round10, pc_round10,
				       device_round10, mixed_seed);
out:
	memzero_explicit(ap_round10, sizeof(ap_round10));
	memzero_explicit(pc_round10, sizeof(pc_round10));
	memzero_explicit(device_round10, sizeof(device_round10));
	return ret;
}

/*
 * Build the captured type-0x11 mode-0 packet AES context.
 *
 * Static analysis confirms that the mixed seed produced above is used
 * directly as the AES-128 key for the mode-0 188-byte record transform.
 * The caller supplies the selected AP key, a session-scoped PC/session key,
 * and the 16-byte device-information block. This helper has no USB I/O and
 * does not generate, persist, print, or expose the session key.
 *
 * parameter_high may be NULL. When supplied, it receives the 16 reversed
 * mixed-seed bytes used as the high bytes in the type-0x11 0x13 parameters.
 */
static inline int
ub320i_crypto_init_type11_packet_aes(
		const ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 pc_session_key[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE],
		struct crypto_aes_ctx *packet_aes,
		ub320i_crypto_u8 parameter_high[UB320I_CRYPTO_PARAMETER_COUNT])
{
	ub320i_crypto_u8 mixed_seed[UB320I_CRYPTO_AES128_KEY_SIZE];
	int ret;

	if (!ap_key || !pc_session_key || !device_info || !packet_aes)
		return -EINVAL;

	memset(packet_aes, 0, sizeof(*packet_aes));
	ret = ub320i_crypto_derive_mixed_seed(ap_key, pc_session_key,
					     device_info, mixed_seed);
	if (ret)
		goto out;

	ret = aes_expandkey(packet_aes, mixed_seed, AES_KEYSIZE_128);
	if (!ret && parameter_high)
		ret = ub320i_crypto_seed_to_parameter_high_bytes(
			mixed_seed, parameter_high);

out:
	memzero_explicit(mixed_seed, sizeof(mixed_seed));
	if (ret)
		memzero_explicit(packet_aes, sizeof(*packet_aes));
	return ret;
}
#endif /* __KERNEL__ */

#endif /* UB320I_CRYPTO_H */
