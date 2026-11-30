/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CALLBACK_CHANNEL_H
#define UB320I_CALLBACK_CHANNEL_H

/*
 * Recovered per-channel callback extension layout from the original x64
 * Windows driver. This is a Linux-side description, not a Windows ABI
 * structure to be overlaid on arbitrary memory.
 */
#ifdef __KERNEL__
#include <linux/types.h>
typedef u8 ub320i_callback_channel_u8;
typedef u32 ub320i_callback_channel_u32;
#else
#include <stdint.h>
#include <stddef.h>
typedef uint8_t ub320i_callback_channel_u8;
typedef uint32_t ub320i_callback_channel_u32;
#endif

#define UB320I_CALLBACK_CHANNEL_COUNT          2u
#define UB320I_CALLBACK_CHANNEL_STRIDE          0x11cu
#define UB320I_CALLBACK_CHANNEL_SNAPSHOT_SIZE  0x41u
#define UB320I_CALLBACK_CHANNEL_BUFFER_SIZE    0xb7u

#define UB320I_CALLBACK_CHANNEL_ACTIVE_OFFSET       0x00u
#define UB320I_CALLBACK_CHANNEL_STATE_OFFSET        0x04u
#define UB320I_CALLBACK_CHANNEL_PRODUCER_OFFSET     0x14u
#define UB320I_CALLBACK_CHANNEL_CONSUMER_OFFSET     0x18u
#define UB320I_CALLBACK_CHANNEL_SNAPSHOT_OFFSET     0x1cu
#define UB320I_CALLBACK_CHANNEL_BUFFER_OFFSET       0x62u

/*
 * The per-channel record begins at Windows device-extension offset 0x3A8
 * plus channel * 0x11C. Reserved spans are intentionally opaque.
 */
struct ub320i_callback_channel_state {
        ub320i_callback_channel_u8 active_marker;       /* +0x00 */
        ub320i_callback_channel_u8 reserved_01[3];
        ub320i_callback_channel_u32 state;              /* +0x04 */
        ub320i_callback_channel_u8 reserved_08[0x0c];
        ub320i_callback_channel_u32 producer_counter;   /* +0x14 */
        ub320i_callback_channel_u32 consumer_counter;   /* +0x18 */
        ub320i_callback_channel_u8 snapshot[
                UB320I_CALLBACK_CHANNEL_SNAPSHOT_SIZE]; /* +0x1C */
        ub320i_callback_channel_u8 reserved_5d[5];
        ub320i_callback_channel_u8 buffered[
                UB320I_CALLBACK_CHANNEL_BUFFER_SIZE];  /* +0x62 */
        ub320i_callback_channel_u8 reserved_119[3];
};

#endif /* UB320I_CALLBACK_CHANNEL_H */
