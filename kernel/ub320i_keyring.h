/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_KEYRING_H
#define UB320I_KEYRING_H

/*
 * AP-key provisioning through a kernel-only logon key.
 *
 * request_key() must be called from the userspace caller's task context
 * (the driver's write-only sysfs store), not from USB probe or a worker.
 * The returned key reference can then be retained and used from later kernel
 * contexts without searching the caller's keyrings again.
 */
#ifdef __KERNEL__
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/key.h>
#include <linux/string.h>

#include "ub320i_crypto.h"

#define UB320I_AP_KEY_DESCRIPTION "ub320i:ap-key"
#define UB320I_AP_KEY_SIZE        16u

#ifdef CONFIG_KEYS
#include <keys/user-type.h>

static inline int
ub320i_keyring_validate_ap_key(struct key *key)
{
	const struct user_key_payload *payload;
	int ret = 0;

	if (!key)
		return -EINVAL;

	down_read(&key->sem);
	ret = key_validate(key);
	if (!ret) {
		payload = user_key_payload_locked(key);
		if (!payload)
			ret = -EKEYREVOKED;
		else if (payload->datalen != UB320I_AP_KEY_SIZE)
			ret = -EINVAL;
	}
	up_read(&key->sem);
	return ret;
}

static inline struct key *
ub320i_keyring_request_ap_key(void)
{
	struct key *key;
	int ret;

	key = request_key(&key_type_logon, UB320I_AP_KEY_DESCRIPTION, NULL);
	if (IS_ERR(key))
		return key;

	ret = ub320i_keyring_validate_ap_key(key);
	if (ret) {
		key_put(key);
		return ERR_PTR(ret);
	}
	return key;
}

/*
 * Copy only at the point of use. The caller must wipe its destination after
 * use. Revocation between provisioning and use is reported, not bypassed.
 */
static inline int
ub320i_keyring_copy_ap_key(struct key *key,
			   ub320i_crypto_u8 output[UB320I_AP_KEY_SIZE])
{
	const struct user_key_payload *payload;
	int ret = 0;

	if (!key || !output)
		return -EINVAL;

	down_read(&key->sem);
	ret = key_validate(key);
	if (!ret) {
		payload = user_key_payload_locked(key);
		if (!payload)
			ret = -EKEYREVOKED;
		else if (payload->datalen != UB320I_AP_KEY_SIZE)
			ret = -EINVAL;
		else
			memcpy(output, payload->data, UB320I_AP_KEY_SIZE);
	}
	up_read(&key->sem);

	if (ret)
		memzero_explicit(output, UB320I_AP_KEY_SIZE);
	return ret;
}
#else /* CONFIG_KEYS */
static inline struct key *ub320i_keyring_request_ap_key(void)
{
	return ERR_PTR(-EOPNOTSUPP);
}
static inline int
ub320i_keyring_copy_ap_key(struct key *key,
			   ub320i_crypto_u8 output[UB320I_AP_KEY_SIZE])
{
	if (output)
		memzero_explicit(output, UB320I_AP_KEY_SIZE);
	return -EOPNOTSUPP;
}
#endif /* CONFIG_KEYS */
#endif /* __KERNEL__ */

#endif /* UB320I_KEYRING_H */
