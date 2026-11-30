/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_PID_LIST_PROPERTY_H
#define UB320I_PID_LIST_PROPERTY_H

/*
 * Pure parser for the archived Windows BDA PID-list property payload.
 *
 * The parser reproduces the selector-1 payload decoding only. It does not
 * validate the parent device state, write the bridge PID table, or change
 * reader/channel state.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_pid_list_u8;
typedef u16 ub320i_pid_list_u16;
typedef u32 ub320i_pid_list_u32;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t ub320i_pid_list_u8;
typedef uint16_t ub320i_pid_list_u16;
typedef uint32_t ub320i_pid_list_u32;
#endif

#define UB320I_PID_LIST_PROPERTY_MAX_ENTRIES 32u
#define UB320I_PID_LIST_PROPERTY_MAX_BYTES \
        (UB320I_PID_LIST_PROPERTY_MAX_ENTRIES * 2u)

struct ub320i_pid_list_property {
        ub320i_pid_list_u32 count;
        ub320i_pid_list_u16 pids[UB320I_PID_LIST_PROPERTY_MAX_ENTRIES];
};

/*
 * Decode an even-length little-endian array of up to 32 16-bit PIDs.
 * Values are preserved exactly: the Windows list handler does not apply the
 * 13-bit mask used by the separate single-PID property operation.
 *
 * The output is a fixed 32-entry table with unused slots zero-filled. A
 * non-NULL payload is required even for a zero-length list, matching the
 * recovered handler's non-NULL array precondition. The Windows handler also
 * has two independent device-context conditions that this parser does not
 * model: the dword at +0x680 must be nonzero, and the dword at +0x684 controls
 * whether the table writer is bypassed (value 1 bypasses it).
 *
 * Validation failures leave the caller's output structure unchanged.
 */
static inline int
ub320i_pid_list_property_parse(
        const ub320i_pid_list_u8 *payload,
        size_t payload_length,
        struct ub320i_pid_list_property *property)
{
        struct ub320i_pid_list_property parsed;
        size_t count;
        size_t i;

        if (!payload || !property || (payload_length & 1u))
                return -EINVAL;

        count = payload_length / 2u;
        if (count > UB320I_PID_LIST_PROPERTY_MAX_ENTRIES)
                return -E2BIG;

        parsed.count = (ub320i_pid_list_u32)count;
        for (i = 0; i < UB320I_PID_LIST_PROPERTY_MAX_ENTRIES; i++) {
                if (i < count) {
                        parsed.pids[i] =
                                (ub320i_pid_list_u16)payload[i * 2u] |
                                ((ub320i_pid_list_u16)payload[i * 2u + 1u]
                                 << 8);
                } else {
                        parsed.pids[i] = 0;
                }
        }

        *property = parsed;
        return 0;
}

#endif /* UB320I_PID_LIST_PROPERTY_H */
