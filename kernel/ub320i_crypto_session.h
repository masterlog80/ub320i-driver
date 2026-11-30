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
 * The deterministic initializer accepts explicit inputs. A separately named
 * experimental helper can use a fresh random PC key, but it is not selected
 * implicitly and remains unvalidated on hardware. The session retains only
 * the AES context and derived 0x13 parameter bytes.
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
 * Derive a session only when the caller has obtained the exact device-
 * extension fields used by the Windows implementation. The three fields are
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
 * request 0x0C. This keeps the extension offsets in one tested parser rather
 * than requiring callers to manufacture three independent field pointers.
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
 * Experimental Linux alternative to the Windows-derived PC key.
 *
 * The property-ID-9 path validates the AP-key block but consumes the PC-key
 * block as a derivation input without an independent allow-list check. A
 * fresh CSPRNG key per initialized device session is therefore plausible,
 * but has not yet been validated by live hardware reception. The key exists
 * only on the stack and is explicitly wiped after derivation.
 */
static inline int
ub320i_crypto_session_derive_random_from_config(
                struct ub320i_crypto_session *session,
                const ub320i_crypto_u8 config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE])
{
        ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE];
        ub320i_crypto_u8 pc_session_key[UB320I_CRYPTO_AES128_KEY_SIZE];
        int ret;

        if (!session || !config)
                return -EINVAL;

        ret = ub320i_crypto_copy_default_ap_key(ap_key);
        if (ret)
                return ret;

        get_random_bytes(pc_session_key, sizeof(pc_session_key));
        ret = ub320i_crypto_session_derive_from_config(
                        session, ap_key, pc_session_key, config);

        memzero_explicit(ap_key, sizeof(ap_key));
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
