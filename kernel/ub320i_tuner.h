/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TUNER_H
#define UB320I_TUNER_H

/*
 * Host-testable reconstruction of the KWorld UB320-i tuner initialization and
 * ISDB-T channel selector. These are offline helpers only: no probe/startup
 * path calls them.
 *
 * Frequencies are in kHz. The table and +/-1000 kHz matching tolerance come
 * from the original x86/x64 KWorld driver; tuner writes retain the vendor's
 * encoded address byte 0xC0 and its surrounding 0xEE:0x02 gate transaction.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_tuner_u8;
typedef u32 ub320i_tuner_u32;
#else
#include <errno.h>
#include <stdint.h>
typedef uint8_t ub320i_tuner_u8;
typedef uint32_t ub320i_tuner_u32;
#endif

#include "ub320i_transport.h"

#define UB320I_TUNER_INIT_REGISTER_COUNT          8u
#define UB320I_TUNER_CHANNEL_COUNT              56u
#define UB320I_TUNER_FREQUENCY_TOLERANCE_KHZ  1000u
#define UB320I_TUNER_REGISTER_5_VALUE          0x70u
#define UB320I_TUNER_ENCODED_ADDRESS            0xc0u

struct ub320i_tuner_channel {
        ub320i_tuner_u8 channel;
        ub320i_tuner_u32 center_frequency_khz;
        ub320i_tuner_u8 register_6;
        ub320i_tuner_u8 register_7;
};

struct ub320i_tuner_init_register {
        ub320i_tuner_u8 reg;
        ub320i_tuner_u8 value;
};

/*
 * The eight-byte initialization block written by the original driver at
 * VA 0x1AD80. The full block appears twice in the USB capture; this helper
 * models one invocation of that routine.
 */
static const struct ub320i_tuner_init_register ub320i_tuner_init_registers[
        UB320I_TUNER_INIT_REGISTER_COUNT] = {
        { 0x00, 0x10 },
        { 0x01, 0xf1 },
        { 0x02, 0xd8 },
        { 0x03, 0x9d },
        { 0x04, 0x09 },
        { 0x05, 0x70 },
        { 0x06, 0x67 },
        { 0x07, 0xa0 },
};

/*
 * Byte-identical 56-record channel table recovered from the vendor x86/x64
 * driver. Keep the encoded register bytes as captured; do not infer a 7-bit
 * physical I2C address from the vendor's 0xC0 byte.
 */
static const struct ub320i_tuner_channel ub320i_tuner_channels[
        UB320I_TUNER_CHANNEL_COUNT] = {
        { 13, 473000, 0x67, 0xa0 },
        { 14, 479000, 0x68, 0xf0 },
        { 15, 485000, 0x6a, 0x40 },
        { 16, 491000, 0x6b, 0x90 },
        { 17, 497000, 0x6c, 0xe0 },
        { 18, 503000, 0x6e, 0x30 },
        { 19, 509000, 0x6f, 0x80 },
        { 20, 515000, 0x70, 0xd0 },
        { 21, 521000, 0x72, 0x20 },
        { 22, 527000, 0x73, 0x70 },
        { 23, 533000, 0x74, 0xc0 },
        { 24, 539000, 0x76, 0x10 },
        { 25, 545000, 0x77, 0x60 },
        { 26, 551000, 0x78, 0xb0 },
        { 27, 557000, 0x7a, 0x00 },
        { 28, 563000, 0x7b, 0x50 },
        { 29, 569000, 0x7c, 0xa0 },
        { 30, 575000, 0x7d, 0xf0 },
        { 31, 581000, 0x7f, 0x40 },
        { 32, 587000, 0x80, 0x90 },
        { 33, 593000, 0x81, 0xe0 },
        { 34, 599000, 0x83, 0x30 },
        { 35, 605000, 0x84, 0x80 },
        { 36, 611000, 0x85, 0xd0 },
        { 37, 617000, 0x87, 0x20 },
        { 38, 623000, 0x88, 0x70 },
        { 39, 629000, 0x89, 0xc0 },
        { 40, 635000, 0x8b, 0x10 },
        { 41, 641000, 0x8c, 0x60 },
        { 42, 647000, 0x8d, 0xb0 },
        { 43, 653000, 0x8f, 0x00 },
        { 44, 659000, 0x90, 0x50 },
        { 45, 665000, 0x91, 0xa0 },
        { 46, 671000, 0x92, 0xf0 },
        { 47, 677000, 0x94, 0x40 },
        { 48, 683000, 0x95, 0x90 },
        { 49, 689000, 0x96, 0xe0 },
        { 50, 695000, 0x98, 0x30 },
        { 51, 701000, 0x99, 0x80 },
        { 52, 707000, 0x9a, 0xd0 },
        { 53, 713000, 0x9c, 0x20 },
        { 54, 719000, 0x9d, 0x70 },
        { 55, 725000, 0x9e, 0xc0 },
        { 56, 731000, 0xa0, 0x10 },
        { 57, 737000, 0xa1, 0x60 },
        { 58, 743000, 0xa2, 0xb0 },
        { 59, 749000, 0xa4, 0x00 },
        { 60, 755000, 0xa5, 0x50 },
        { 61, 761000, 0xa6, 0xa0 },
        { 62, 767000, 0xa7, 0xf0 },
        { 63, 773000, 0xa9, 0x40 },
        { 64, 779000, 0xaa, 0x90 },
        { 65, 785000, 0xab, 0xe0 },
        { 66, 791000, 0xad, 0x30 },
        { 67, 797000, 0xae, 0x80 },
        { 68, 803000, 0xaf, 0xd0 },
};

/*
 * Perform one exact vendor tuner initialization pass (VA 0x1AD80). Each
 * register write is individually bracketed by the observed 0xEE:0x02 gate
 * transaction. This does not issue the separate bridge/demod startup
 * sequence and is not called by probe or startup.
 */
static inline int
ub320i_transport_tuner_initialize(const struct ub320i_transport_io *io)
{
        unsigned int i;

        if (!io || !io->control_in)
                return -EINVAL;

        for (i = 0; i < UB320I_TUNER_INIT_REGISTER_COUNT; i++) {
                const struct ub320i_tuner_init_register *entry =
                        &ub320i_tuner_init_registers[i];
                ub320i_tuner_u8 value = entry->value;
                int ret;

                ret = ub320i_transport_i2c_write_gated(
                        io, UB320I_TUNER_ENCODED_ADDRESS,
                        entry->reg, &value, 1);
                if (ret)
                        return ret;
        }

        return 0;
}

/*
 * Match the vendor frequency selector: a requested frequency must be within
 * +/-1000 kHz of one table center. Frequencies are never rounded or clamped.
 */
static inline int
ub320i_tuner_lookup_frequency(
        ub320i_tuner_u32 frequency_khz,
        const struct ub320i_tuner_channel **selected)
{
        unsigned int i;

        if (!selected)
                return -EINVAL;

        *selected = NULL;
        for (i = 0; i < UB320I_TUNER_CHANNEL_COUNT; i++) {
                ub320i_tuner_u32 center =
                        ub320i_tuner_channels[i].center_frequency_khz;
                ub320i_tuner_u32 difference =
                        frequency_khz > center ?
                        frequency_khz - center : center - frequency_khz;

                if (difference <= UB320I_TUNER_FREQUENCY_TOLERANCE_KHZ) {
                        *selected = &ub320i_tuner_channels[i];
                        return 0;
                }
        }

        return -ERANGE;
}

/*
 * Program the channel-zero tuner selector registers in vendor order:
 *   0xC0:05 = 0x70
 *   0xC0:06 = table byte A
 *   0xC0:07 = table byte B
 *
 * Each register write uses the observed 0xEE:02 gate-open / 0xC0 write /
 * 0xEE:02 gate-close wrapper. The 30 ms post-selection delay follows the
 * vendor frequency routine. This helper is mockable and is not called by
 * probe or startup; successful writes do not imply tuner lock or reception.
 */
static inline int
ub320i_transport_tuner_set_frequency(
        const struct ub320i_transport_io *io,
        ub320i_tuner_u32 frequency_khz,
        ub320i_tuner_u8 *selected_channel)
{
        static const ub320i_tuner_u8 registers[] = { 0x05, 0x06, 0x07 };
        ub320i_tuner_u8 values[3];
        const struct ub320i_tuner_channel *channel;
        unsigned int i;
        int ret;

        if (!io || !io->control_in)
                return -EINVAL;

        ret = ub320i_tuner_lookup_frequency(frequency_khz, &channel);
        if (ret)
                return ret;

        values[0] = UB320I_TUNER_REGISTER_5_VALUE;
        values[1] = channel->register_6;
        values[2] = channel->register_7;

        for (i = 0; i < 3; i++) {
                ret = ub320i_transport_i2c_write_gated(
                        io, UB320I_TUNER_ENCODED_ADDRESS,
                        registers[i], &values[i], 1);
                if (ret)
                        return ret;
        }

        if (io->delay_ms)
                io->delay_ms(io->context, 30);

        if (selected_channel)
                *selected_channel = channel->channel;
        return 0;
}

#endif /* UB320I_TUNER_H */
