/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CALLBACK_PREDICATE_H
#define UB320I_CALLBACK_PREDICATE_H

/*
 * Transport-backed wrapper for the Windows callback helper at VA 0x1AEDC.
 *
 * The helper is channel-zero-only. It reads one byte from encoded address
 * 0xEE, register 0x32, using the recovered ten-attempt/10-ms request-0x02
 * retry wrapper, then applies the opaque 0x0A bit predicate.
 *
 * This remains an injected-transport helper with no production caller.
 */
#include "ub320i_callback_recovery.h"
#include "ub320i_transport.h"

static inline ub320i_callback_u8
ub320i_transport_callback_predicate(const struct ub320i_transport_io *io,
                                    ub320i_transport_u8 channel)
{
        ub320i_transport_u8 raw_value = 0;
        int ret;

        if (channel != 0u)
                return 0;

        ret = ub320i_transport_i2c_read_retry(
                io, 0xee, 0x32, 0, &raw_value, 1);
        return ub320i_callback_predicate_from_read(ret == 0, raw_value);
}

#endif /* UB320I_CALLBACK_PREDICATE_H */
