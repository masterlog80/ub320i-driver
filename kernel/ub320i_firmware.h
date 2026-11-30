/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_FIRMWARE_H
#define UB320I_FIRMWARE_H

/*
 * Immutable firmware image layout recovered from the vendor loader.
 * This header is shared with host tests; it performs no I/O.
 */
#ifdef __KERNEL__
#include <linux/types.h>
typedef u8 ub320i_fw_u8;
typedef u16 ub320i_fw_u16;
#else
#include <stdint.h>
typedef uint8_t ub320i_fw_u8;
typedef uint16_t ub320i_fw_u16;
#endif

#define UB320I_FIRMWARE_SIZE       0x4000u
#define UB320I_FIRMWARE_WINDEX     0x55dcu
#define UB320I_FW_SEGMENT_COUNT    4u

struct ub320i_fw_segment {
	ub320i_fw_u8 request;
	ub320i_fw_u16 offset;
	ub320i_fw_u16 length;
};

/*
 * The gaps in the 16 KiB image are intentional: only 10 KiB are uploaded.
 * Segment order and setup fields match the captured cold-device transfers.
 */
static const struct ub320i_fw_segment ub320i_fw_segments[
		UB320I_FW_SEGMENT_COUNT] = {
	{ .request = 0xab, .offset = 0x0000, .length = 0x0c00 },
	{ .request = 0xab, .offset = 0x2000, .length = 0x0400 },
	{ .request = 0xab, .offset = 0x2800, .length = 0x1000 },
	{ .request = 0xac, .offset = 0x3800, .length = 0x0800 },
};

#endif /* UB320I_FIRMWARE_H */
