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
 * All derivation inputs are explicit. No host identifier, USB descriptor, or
 * random substitute is silently promoted to a validated device-session key.
 * The session retains only the AES context and derived 0x13 parameter bytes.
 */
#ifdef __KERNEL__
#include <crypto/aes.h>
#include <linux/errno.h>
#include <linux/random.h>
#include <linux/string.h>
#include <linux/types.h>

#include "ub320i_crypto.h"

struct ub320i_crypto_session {
	struct crypto_aes_ctx packet_aes;
	ub320i_crypto_u8 parameter_high[UB320I_CRYPTO_PARAMETER_COUNT];
	bool initialized;
};


/*
 * Deterministic initializer used by the CPU-only KAT and controlled callers.
 * The caller is responsible for selecting an AP key from the confirmed
 * effective HPVR profile; this function does not select or validate that
 * profile. The synthetic candidate AP key is not approved for physical use.
 * pc_session_key is borrowed for this call only; it is not copied into the
 * session object.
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
 * Derive a session only when the caller has obtained the exact device-
 * extension fields used by the Windows implementation and has independently
 * selected the AP key from the confirmed effective HPVR profile. The API does
 * not select or validate the AP-key branch. The three fields are
 * not inferred from USB IDs or zero-filled defaults:
 *   extension_611: 8 bytes
 *   extension_5e3: 2 bytes
 *   extension_5e5: 2 bytes
 *
 * pc_session_key is supplied by the caller. Its Linux generation strategy
 * remains unvalidated against the physical device; this helper deliberately
 * does not invent one.
 */
static inline int
ub320i_crypto_session_derive_from_extension(
                struct ub320i_crypto_session *session,
                const ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE],
                const ub320i_crypto_u8 pc_session_key[
                        UB320I_CRYPTO_AES128_KEY_SIZE],
                const ub320i_crypto_u8 extension_611[8],
                const ub320i_crypto_u8 extension_5e3[2],
                const ub320i_crypto_u8 extension_5e5[2])
{
        ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE];
        int ret;

        if (!session || !ap_key || !pc_session_key || !extension_611 ||
            !extension_5e3 || !extension_5e5)
                return -EINVAL;

        ret = ub320i_crypto_build_device_info_key(
                        extension_611, extension_5e3, extension_5e5,
                        device_info);
        if (!ret)
                ret = ub320i_crypto_session_derive(
                        session, ap_key, pc_session_key, device_info);
        memzero_explicit(device_info, sizeof(device_info));
        if (ret)
                memzero_explicit(session, sizeof(*session));
        return ret;
}

/*
 * Derive from the raw 58-byte device configuration response returned by
 * request 0x0C. The caller must supply an AP key selected from the confirmed
 * effective HPVR profile; this API does not select or validate that branch.
 * This keeps the extension offsets in one tested parser rather than requiring
 * callers to manufacture three independent field pointers.
 */
static inline int
ub320i_crypto_session_derive_from_config(
                struct ub320i_crypto_session *session,
                const ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE],
                const ub320i_crypto_u8 pc_session_key[
                        UB320I_CRYPTO_AES128_KEY_SIZE],
                const ub320i_crypto_u8 config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE])
{
        ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE];
        int ret;

        if (!session || !ap_key || !pc_session_key || !config)
                return -EINVAL;

        ret = ub320i_crypto_build_device_info_from_config(config,
                                                          device_info);
        if (!ret)
                ret = ub320i_crypto_session_derive(session, ap_key,
                                                   pc_session_key,
                                                   device_info);
        memzero_explicit(device_info, sizeof(device_info));
        if (ret)
                memzero_explicit(session, sizeof(*session));
        return ret;
}

/*
 * Linux replacement for HPVR's machine-fingerprint PC key. The Windows
 * driver does not validate this second property-ID-9 block against the AP
 * candidate tables; it is an AES input used to derive both the host packet
 * context and the matching 0x13 device parameters.
 *
 * This is a static-analysis-based Linux design, not hardware-validated. The
 * caller must supply an AP key selected from the confirmed effective HPVR
 * profile; this API does not select or validate that branch. The random input
 * is generated per session, never retained or logged, and wiped immediately
 * after deriving the session state.
 */
static inline int
ub320i_crypto_session_derive_random_from_config(
                struct ub320i_crypto_session *session,
                const ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE],
                const ub320i_crypto_u8 config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE])
{
        ub320i_crypto_u8 pc_session_key[UB320I_CRYPTO_AES128_KEY_SIZE];
        int ret;

        if (!session || !ap_key || !config)
                return -EINVAL;

        get_random_bytes(pc_session_key, sizeof(pc_session_key));
        ret = ub320i_crypto_session_derive_from_config(
                session, ap_key, pc_session_key, config);
        memzero_explicit(pc_session_key, sizeof(pc_session_key));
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
