/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_MODE_H
#define UB320I_STREAM_MODE_H

/*
 * Select the type-0x11 packet-processing branch reconstructed from the
 * Windows BDA driver.
 *
 * This is deliberately a pure decision helper. It does not issue the
 * capability request, initialize a crypto session, or start a stream.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_mode_u8;
#else
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t ub320i_mode_u8;
#endif

#define UB320I_STREAM_DEVICE_TYPE_11 0x11u

enum ub320i_stream_transform_mode {
	UB320I_STREAM_TRANSFORM_COPY = 0,
	UB320I_STREAM_TRANSFORM_TYPE11_AES = 1,
};

 /*
  * Windows behavior for device type 0x11:
  * - capability flag == 1: copy each 188-byte record unchanged;
  * - capability flag == 0: normalize C7 sync and apply type-0x11 AES.
  *
  * A separate nonzero stream-mode flag dispatches to another routine whose
  * behavior is not reconstructed. Reject it rather than silently applying
  * the type-0x11 AES path.
  */
static inline int
ub320i_stream_mode_select(ub320i_mode_u8 device_type,
			  bool capability_probe_succeeded,
			  ub320i_mode_u8 alternate_stream_mode,
			  enum ub320i_stream_transform_mode *mode)
{
	if (!mode)
		return -EINVAL;
	if (device_type != UB320I_STREAM_DEVICE_TYPE_11)
		return -EOPNOTSUPP;
	if (alternate_stream_mode)
		return -EOPNOTSUPP;

	*mode = capability_probe_succeeded ?
		UB320I_STREAM_TRANSFORM_COPY :
		UB320I_STREAM_TRANSFORM_TYPE11_AES;
	return 0;
}

#endif /* UB320I_STREAM_MODE_H */
