/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CRYPTO_SESSION_TRANSPORT_H
#define UB320I_CRYPTO_SESSION_TRANSPORT_H

/*
 * Explicit bridge from an initialized private type-0x11 session to the
 * captured request-0x13 parameter transport.
 *
 * This helper has USB side effects only through the caller-supplied I/O
 * callbacks. It is not called by probe(), startup, stream setup, or disconnect.
 * Tests use a mock callback; the production USB adapter remains dormant.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>

#include "ub320i_crypto_session.h"
#include "ub320i_startup.h"

/*
 * Send the session-derived 16 parameter words followed by four repetitions.
 * The existing transport helper preserves the captured 30 ms initial delay,
 * request encoding, status handling, and per-request retry policy.
 *
 * The session remains owned by the caller. Derived high bytes are copied to a
 * temporary array, consumed synchronously, and explicitly wiped on return.
 */
static inline int
ub320i_crypto_session_initialize_parameters(
		const struct ub320i_transport_io *io,
		const struct ub320i_crypto_session *session)
{
	ub320i_crypto_u8 high_bytes[UB320I_CRYPTO_PARAMETER_COUNT];
	ub320i_crypto_u16 parameter;
	unsigned int i;
	int ret;

	if (!io || !session || !session->initialized)
		return -EINVAL;

	for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
		ret = ub320i_crypto_session_parameter(session, i, &parameter);
		if (ret)
			goto out;
		high_bytes[i] = (ub320i_crypto_u8)(parameter >> 8);
	}

	ret = ub320i_crypto_session_repeat_parameter(session, &parameter);
	if (ret)
		goto out;

	ret = ub320i_transport_parameter_initialize(
			io, high_bytes, (ub320i_crypto_u8)(parameter >> 8));

out:
	memzero_explicit(high_bytes, sizeof(high_bytes));
	return ret;
}
#endif /* __KERNEL__ */

#endif /* UB320I_CRYPTO_SESSION_TRANSPORT_H */
