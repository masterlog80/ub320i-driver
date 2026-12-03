/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_MODE_H
#define UB320I_STREAM_MODE_H

/*
 * Select and apply the type-0x11 packet-processing branch reconstructed
 * from the Windows BDA driver. These helpers are pure: they issue no USB
 * requests, initialize no crypto session, and start no stream.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_mode_u8;
#else
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_mode_u8;
#endif

#define UB320I_STREAM_DEVICE_TYPE_11 0x11u
#define UB320I_STREAM_MODE_RECORD_SIZE 188u
#define UB320I_STREAM_MODE_SYNC 0xc7u

enum ub320i_stream_transform_mode {
	UB320I_STREAM_TRANSFORM_COPY = 0,
	UB320I_STREAM_TRANSFORM_TYPE11_AES = 1,
	/*
	 * Payload bytes 4..187 are XORed with one session byte (the value written
	 * to the last 0x13 parameter slot). This is what the committed Windows
	 * capture and the hardware both show; see
	 * docs/PAYLOAD-XOR-SCRAMBLING-2026-12-03.md.
	 */
	UB320I_STREAM_TRANSFORM_TYPE11_XOR = 2,
};

typedef int (*ub320i_stream_record_transform_fn)(
		void *context,
		ub320i_mode_u8 record[UB320I_STREAM_MODE_RECORD_SIZE]);

/*
 * Windows behavior for device type 0x11:
 * - capability flag == 1: copy the packet after the preceding sync stage;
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

	/*
	 * Capability-false branch: the stream is XOR-scrambled, not AES. The AES
	 * transform is kept (KAT module, ub320i_stream.h) but no longer selected:
	 * XORing a capture's payloads with the last parameter byte makes every PSI
	 * section CRC32 validate; the AES path produced unparseable payloads on
	 * hardware.
	 */
	*mode = capability_probe_succeeded ?
		UB320I_STREAM_TRANSFORM_COPY :
		UB320I_STREAM_TRANSFORM_TYPE11_XOR;
	return 0;
}

/*
 * Apply the packet-stage behavior after the 188-byte C7 framer. The Windows
 * sync stage clears bit 7 at each packet boundary before the selected
 * copy/AES packet routine. For AES mode, the caller supplies the exact
 * transform implementation and its context.
 */
static inline int
ub320i_stream_record_process(
		enum ub320i_stream_transform_mode mode,
		const ub320i_mode_u8 raw[UB320I_STREAM_MODE_RECORD_SIZE],
		ub320i_mode_u8 output[UB320I_STREAM_MODE_RECORD_SIZE],
		ub320i_stream_record_transform_fn transform,
		void *transform_context)
{
	if (!raw || !output)
		return -EINVAL;
	if (raw[0] != UB320I_STREAM_MODE_SYNC)
		return -EBADMSG;
	if ((mode == UB320I_STREAM_TRANSFORM_TYPE11_AES ||
	     mode == UB320I_STREAM_TRANSFORM_TYPE11_XOR) && !transform)
		return -ENOKEY;
	if (mode != UB320I_STREAM_TRANSFORM_COPY &&
	    mode != UB320I_STREAM_TRANSFORM_TYPE11_AES &&
	    mode != UB320I_STREAM_TRANSFORM_TYPE11_XOR)
		return -EINVAL;

	memcpy(output, raw, UB320I_STREAM_MODE_RECORD_SIZE);
	output[0] &= 0x7fu;

	if (mode == UB320I_STREAM_TRANSFORM_COPY)
		return 0;

	return transform(transform_context, output);
}

#endif /* UB320I_STREAM_MODE_H */
