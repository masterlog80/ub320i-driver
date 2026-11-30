/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_PID_PROPERTY_H
#define UB320I_PID_PROPERTY_H

/*
 * Pure parser for the archived Windows single-PID BDA property payload.
 *
 * This only reproduces the byte extraction and arithmetic observed in the
 * x64 handler at VA 0x17758. It does not perform bridge I/O, update device
 * state, stop/start the reader, or assign meaning to the opaque bytes.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_pid_property_u8;
typedef u16 ub320i_pid_property_u16;
typedef u32 ub320i_pid_property_u32;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t ub320i_pid_property_u8;
typedef uint16_t ub320i_pid_property_u16;
typedef uint32_t ub320i_pid_property_u32;
#endif

#define UB320I_SINGLE_PID_PROPERTY_SIZE 8u
#define UB320I_SINGLE_PID_MASK          0x1fffu
#define UB320I_SINGLE_PID_SETTING_MAX   40u

struct ub320i_single_pid_property {
        ub320i_pid_property_u16 pid;
        ub320i_pid_property_u8 opaque_byte_2;
        ub320i_pid_property_u8 reserved_byte_3;
        ub320i_pid_property_u32 raw_value;
        ub320i_pid_property_u32 bounded_value;
};

/*
 * Parse the exact 8-byte property input:
 *   [0..1] little-endian PID, masked to 13 bits;
 *   [2]    copied opaque byte;
 *   [3]    unused/reserved byte preserved for diagnostics;
 *   [4..7] little-endian value, transformed as ceil(value / 5), clamped
 *          to 40, with zero replaced by one.
 *
 * The resulting bounded_value is deliberately not named as a PID count,
 * buffer count, or timeout because its downstream semantic purpose is not
 * established by the disassembly.
 */
static inline int
ub320i_single_pid_property_parse(
        const ub320i_pid_property_u8 *payload,
        size_t payload_length,
        struct ub320i_single_pid_property *property)
{
        ub320i_pid_property_u32 value;
        ub320i_pid_property_u32 bounded;

        if (!payload || !property ||
            payload_length != UB320I_SINGLE_PID_PROPERTY_SIZE)
                return -EINVAL;

        property->pid = (ub320i_pid_property_u16)(
                ((ub320i_pid_property_u16)payload[0]) |
                ((ub320i_pid_property_u16)payload[1] << 8));
        property->pid &= UB320I_SINGLE_PID_MASK;
        property->opaque_byte_2 = payload[2];
        property->reserved_byte_3 = payload[3];

        value = (ub320i_pid_property_u32)payload[4] |
                ((ub320i_pid_property_u32)payload[5] << 8) |
                ((ub320i_pid_property_u32)payload[6] << 16) |
                ((ub320i_pid_property_u32)payload[7] << 24);
        bounded = value / 5u;
        if (value % 5u)
                bounded++;
        if (bounded > UB320I_SINGLE_PID_SETTING_MAX)
                bounded = UB320I_SINGLE_PID_SETTING_MAX;
        if (!bounded)
                bounded = 1u;

        property->raw_value = value;
        property->bounded_value = bounded;
        return 0;
}

#endif /* UB320I_PID_PROPERTY_H */
