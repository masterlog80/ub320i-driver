/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_FRONTEND_STATUS_H
#define UB320I_FRONTEND_STATUS_H

/*
 * Reconstructed frontend status metrics from the original KWorld Windows
 * driver. They are wired into the dormant DVB frontend callbacks, but the
 * frontend is not registered from probe.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_frontend_u8;
typedef u16 ub320i_frontend_u16;
#else
#include <stdbool.h>
#include <errno.h>
#include <stdint.h>
typedef uint8_t ub320i_frontend_u8;
typedef uint16_t ub320i_frontend_u16;
#endif

#include "ub320i_transport.h"

#define UB320I_FRONTEND_STATUS_ADDRESS 0xeeu
#define UB320I_FRONTEND_STATUS_LOCK_REGISTER 0x32u
#define UB320I_FRONTEND_STATUS_QUALITY_FIRST_REGISTER 0x20u
#define UB320I_FRONTEND_STATUS_QUALITY_MODE_REGISTER 0x21u
#define UB320I_FRONTEND_STATUS_QUALITY_HIGH_REGISTER 0xd8u
#define UB320I_FRONTEND_STATUS_QUALITY_LOW_REGISTER 0xd9u

#define UB320I_FRONTEND_QUALITY_MODE0_INTERVALS 22u
#define UB320I_FRONTEND_QUALITY_MODE1_INTERVALS 18u

/*
 * Windows VA 0x1AEDC reads EE:32 and returns true only when both masked
 * bits (0x02 and 0x08) are set. The meaning of those individual bits is not
 * established; preserve the exact combined predicate.
 */
static inline int
ub320i_transport_frontend_lock_indicator(
        const struct ub320i_transport_io *io,
        ub320i_frontend_u8 channel,
        bool *locked)
{
        ub320i_frontend_u8 value = 0;
        int ret;

        if (!io || !io->control_in || !locked)
                return -EINVAL;

        *locked = false;
        if (channel != 0)
                return 0;

        ret = ub320i_transport_i2c_read_retry(
                io, UB320I_FRONTEND_STATUS_ADDRESS,
                UB320I_FRONTEND_STATUS_LOCK_REGISTER, 0, &value, 1);
        if (ret)
                return ret;

        *locked = (value & 0x0au) == 0x0au;
        return 0;
}

/*
 * The Windows signal-value getter (VA 0x1AF28) uses two calibration tables.
 * mode is bit 2 of EE:21; raw is ((EE:D8 & 0x03) << 8) | EE:D9.
 *
 * Return values are the exact 0..100-scale values recovered from its stack
 * tables. They are not a measured dBm value and should not be relabelled.
 */
static inline ub320i_frontend_u8
ub320i_frontend_quality_from_raw(bool alternate_mode,
                                  ub320i_frontend_u16 raw)
{
        static const ub320i_frontend_u16 mode0_thresholds[
                UB320I_FRONTEND_QUALITY_MODE0_INTERVALS + 1u] = {
                0x32, 0x37, 0x3b, 0x3e, 0x47, 0x51, 0x55, 0x5d,
                0x63, 0x65, 0x6f, 0x74, 0x7d, 0x83, 0x89, 0x92,
                0x9a, 0xa1, 0xa5, 0xad, 0xb1, 0xba, 0xbd,
        };
        static const ub320i_frontend_u8 mode0_values[
                UB320I_FRONTEND_QUALITY_MODE0_INTERVALS] = {
                0x58, 0x52, 0x4c, 0x46, 0x40, 0x3a, 0x34, 0x2e,
                0x28, 0x22, 0x1c, 0x16, 0x10, 0x0a, 0x09, 0x08,
                0x07, 0x06, 0x05, 0x04, 0x03, 0x02,
        };
        static const ub320i_frontend_u16 mode1_thresholds[
                UB320I_FRONTEND_QUALITY_MODE1_INTERVALS + 1u] = {
                0x21, 0x24, 0x26, 0x28, 0x2a, 0x2c, 0x2d, 0x2e,
                0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
                0x38, 0x39, 0x3a,
        };
        static const ub320i_frontend_u8 mode1_values[
                UB320I_FRONTEND_QUALITY_MODE1_INTERVALS] = {
                0x58, 0x52, 0x4c, 0x46, 0x40, 0x3a, 0x34, 0x2e,
                0x28, 0x22, 0x1c, 0x16, 0x10, 0x0a, 0x08, 0x07,
                0x06, 0x05,
        };
        const ub320i_frontend_u16 *thresholds;
        const ub320i_frontend_u8 *values;
        unsigned int count;
        unsigned int i;

        if (alternate_mode) {
                thresholds = mode1_thresholds;
                values = mode1_values;
                count = UB320I_FRONTEND_QUALITY_MODE1_INTERVALS;
        } else {
                thresholds = mode0_thresholds;
                values = mode0_values;
                count = UB320I_FRONTEND_QUALITY_MODE0_INTERVALS;
        }

        if (raw < thresholds[0])
                return 100;
        if (raw >= thresholds[count])
                return 0;

        for (i = 0; i < count; i++) {
                if (raw >= thresholds[i] && raw < thresholds[i + 1u])
                        return values[i];
        }

        return 0;
}

/* Convert BDA's 0..100 quality percentage to DVB's relative 0..65535 SNR. */
static inline ub320i_frontend_u16
ub320i_frontend_quality_to_snr(ub320i_frontend_u8 quality)
{
        if (quality > 100u)
                quality = 100u;
        return (ub320i_frontend_u16)(
                ((ub320i_frontend_u32)quality * 65535u) / 100u);
}

/*
 * Read the vendor signal-quality percentage for channel zero. The Windows
 * BDA quality property first checks EE:32, then reads EE:20..22, EE:D8 and
 * EE:D9. On transport
 * failure this helper returns the error and leaves *quality unchanged.
 */
static inline int
ub320i_transport_frontend_read_quality(
        const struct ub320i_transport_io *io,
        ub320i_frontend_u8 channel,
        ub320i_frontend_u8 *quality)
{
        ub320i_frontend_u8 status[3];
        ub320i_frontend_u8 high;
        ub320i_frontend_u8 low;
        ub320i_frontend_u16 raw;
        bool locked;
        bool alternate_mode;
        int ret;
        unsigned int i;

        if (!io || !io->control_in || !quality)
                return -EINVAL;

        if (channel != 0) {
                *quality = 0;
                return 0;
        }

        ret = ub320i_transport_frontend_lock_indicator(io, channel, &locked);
        if (ret)
                return ret;
        if (!locked) {
                *quality = 0;
                return 0;
        }

        for (i = 0; i < 3; i++) {
                ret = ub320i_transport_i2c_read_retry(
                        io, UB320I_FRONTEND_STATUS_ADDRESS,
                        (ub320i_frontend_u8)(
                                UB320I_FRONTEND_STATUS_QUALITY_FIRST_REGISTER +
                                i),
                        0, &status[i], 1);
                if (ret)
                        return ret;
        }

        ret = ub320i_transport_i2c_read_retry(
                io, UB320I_FRONTEND_STATUS_ADDRESS,
                UB320I_FRONTEND_STATUS_QUALITY_HIGH_REGISTER,
                0, &high, 1);
        if (ret)
                return ret;

        ret = ub320i_transport_i2c_read_retry(
                io, UB320I_FRONTEND_STATUS_ADDRESS,
                UB320I_FRONTEND_STATUS_QUALITY_LOW_REGISTER,
                0, &low, 1);
        if (ret)
                return ret;

        alternate_mode = !!(status[1] & 0x04u);
        raw = ((ub320i_frontend_u16)(high & 0x03u) << 8) | low;
        *quality = ub320i_frontend_quality_from_raw(alternate_mode, raw);
        return 0;
}

#endif /* UB320I_FRONTEND_STATUS_H */
