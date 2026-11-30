/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CRYPTO_SESSION_H
#define UB320I_CRYPTO_SESSION_H

/*
 * Ephemeral type-0x11 crypto-session state.
 *
 * This header only derives host-side state. It does not send USB requests,
 * initialize GPIO, start a stream, or register a DVB adapter. The caller
 * must invoke it only after it has positively identified the warm UB320-i.
 *
 * The PC/session input is generated with the kernel CSPRNG and is never
 * stored in the session object, logged, persisted, or exposed to userspace.
 * Only the AES context and derived 0x13 parameter bytes survive.
 */
#ifdef __KERNEL__
#include <crypto/aes.h>
#include <linux/errno.h>
#include <linux/random.h>
#include <linux/string.h>
#include <linux/types.h>

#include "ub320i_crypto.h"

#define UB320I_CRYPTO_WARM_VENDOR_ID  0x1b80u
#define UB320I_CRYPTO_WARM_PRODUCT_ID 0xb320u

struct ub320i_crypto_session {
	struct crypto_aes_ctx packet_aes;
	ub320i_crypto_u8 parameter_high[UB320I_CRYPTO_PARAMETER_COUNT];
	bool initialized;
};

/*
 * Normal/default AP key recovered from NsDev2.dll. The supplied NsDEV.INI
 * selects DisableEncryption=0, which selects this branch if that relative
 * profile path resolves to the supplied file. The process working-directory
 * caveat is documented in docs/PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md.
 */
static const ub320i_crypto_u8 ub320i_crypto_default_ap_key[
		UB320I_CRYPTO_AES128_KEY_SIZE] = {
	0x07, 0x44, 0xb8, 0x6e, 0xbf, 0x99, 0x46, 0x72,
	0xbd, 0xcb, 0x76, 0x38, 0xd9, 0x86, 0xf0, 0x98,
};

/*
 * Construct the captured device-information AES input for the warm UB320-i:
 * eight zero bytes, VID 1B80, PID B320 (big-endian byte order), then the
 * fixed vendor suffix EF 00 EE FB. Other device IDs are deliberately rejected
 * rather than guessed.
 */
static inline int
ub320i_crypto_build_ub320i_device_info(
		u16 vendor_id, u16 product_id,
		ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE])
{
	static const ub320i_crypto_u8 suffix[
			UB320I_CRYPTO_DEVICE_INFO_SUFFIX_SIZE] = {
		0xef, 0x00, 0xee, 0xfb,
	};

	if (!device_info)
		return -EINVAL;
	if (vendor_id != UB320I_CRYPTO_WARM_VENDOR_ID ||
	    product_id != UB320I_CRYPTO_WARM_PRODUCT_ID)
		return -ENODEV;

	memset(device_info, 0, 8);
	device_info[8] = (ub320i_crypto_u8)(vendor_id >> 8);
	device_info[9] = (ub320i_crypto_u8)vendor_id;
	device_info[10] = (ub320i_crypto_u8)(product_id >> 8);
	device_info[11] = (ub320i_crypto_u8)product_id;
	memcpy(device_info + UB320I_CRYPTO_DEVICE_INFO_PREFIX_SIZE,
	       suffix, sizeof(suffix));
	return 0;
}

/*
 * Deterministic initializer used by the CPU-only KAT. pc_session_key is
 * borrowed for this call only; it is not copied into the session object.
 */
static inline int
ub320i_crypto_session_derive(
		struct ub320i_crypto_session *session,
		const ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 pc_session_key[
			UB320I_CRYPTO_AES128_KEY_SIZE],
		const ub320i_crypto_u8 device_info[
			UB320I_CRYPTO_AES128_KEY_SIZE])
{
	int ret;

	if (!session || !ap_key || !pc_session_key || !device_info)
		return -EINVAL;

	memzero_explicit(session, sizeof(*session));
	ret = ub320i_crypto_init_type11_packet_aes(
			ap_key, pc_session_key, device_info,
			&session->packet_aes, session->parameter_high);
	if (ret) {
		memzero_explicit(session, sizeof(*session));
		return ret;
	}

	session->initialized = true;
	return 0;
}

/*
 * Create an ephemeral Linux session for the warm UB320-i using the normal
 * AP-key branch. The caller provides descriptor IDs from the already matched
 * warm interface. The temporary random PC/session key and device-info input
 * are wiped before returning; the session object retains only derived state.
 */
static inline int
ub320i_crypto_session_init(
		struct ub320i_crypto_session *session,
		u16 vendor_id, u16 product_id)
{
	ub320i_crypto_u8 pc_session_key[UB320I_CRYPTO_AES128_KEY_SIZE];
	ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE];
	int ret;

	if (!session)
		return -EINVAL;

	memzero_explicit(session, sizeof(*session));
	ret = ub320i_crypto_build_ub320i_device_info(
			vendor_id, product_id, device_info);
	if (ret)
		goto out;

	get_random_bytes(pc_session_key, sizeof(pc_session_key));
	ret = ub320i_crypto_session_derive(
			session, ub320i_crypto_default_ap_key,
			pc_session_key, device_info);

out:
	memzero_explicit(pc_session_key, sizeof(pc_session_key));
	memzero_explicit(device_info, sizeof(device_info));
	if (ret)
		memzero_explicit(session, sizeof(*session));
	return ret;
}

/* Retrieve one of the 16 derived high/low parameter words for request 0x13. */
static inline int
ub320i_crypto_session_parameter(
		const struct ub320i_crypto_session *session,
		unsigned int index, u16 *parameter)
{
	if (!session || !session->initialized || !parameter ||
	    index >= UB320I_CRYPTO_PARAMETER_COUNT)
		return -EINVAL;

	*parameter = ((u16)session->parameter_high[index] << 8) |
		     ub320i_crypto_parameter_low_byte(index);
	return 0;
}

/* The vendor sends four final repetitions using the final high byte/low 1E. */
static inline int
ub320i_crypto_session_repeat_parameter(
		const struct ub320i_crypto_session *session, u16 *parameter)
{
	if (!session || !session->initialized || !parameter)
		return -EINVAL;

	*parameter = ((u16)session->parameter_high[
			UB320I_CRYPTO_PARAMETER_COUNT - 1u] << 8) | 0x1e;
	return 0;
}

/* Wipe the derived AES schedule and parameter bytes on teardown. */
static inline void
ub320i_crypto_session_destroy(struct ub320i_crypto_session *session)
{
	if (session)
		memzero_explicit(session, sizeof(*session));
}

#endif /* __KERNEL__ */

#endif /* UB320I_CRYPTO_SESSION_H */
