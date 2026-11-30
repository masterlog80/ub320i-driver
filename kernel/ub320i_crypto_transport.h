/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CRYPTO_TRANSPORT_H
#define UB320I_CRYPTO_TRANSPORT_H

/*
 * Type-0x11 dynamic-parameter transport.
 *
 * The captured Windows sequence sends 16 seed-derived parameter words,
 * followed by four repetitions of the final word. Each request is a
 * synchronous vendor-IN transfer and must return one status byte equal to 1.
 * This helper deliberately has no retry or delay policy.
 */
#include <linux/errno.h>

#include "ub320i_crypto.h"
#include "ub320i_transport.h"

static inline int
ub320i_transport_write_crypto_parameter(
                const struct ub320i_transport_io *io,
                ub320i_transport_u16 parameter)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response = 0;
        int ret;

        if (!io || !io->control_in)
                return -EINVAL;

        ub320i_build_request(&request, UB320I_REQ_PARAMETER_WRITE,
                             parameter, 0, 1);
        ret = io->control_in(io->context, &request, &response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != 1)
                return -EREMOTEIO;
        if (response != UB320I_PARAMETER_STATUS_OK)
                return -EIO;

        return 0;
}

/*
 * Program the 16 parameter-high bytes supplied by an initialized crypto
 * session, then repeat the final parameter four times. The caller is
 * responsible for passing session->parameter_high only after derivation.
 * This function is not called by probe.
 */
static inline int
ub320i_transport_program_crypto_parameters(
                const struct ub320i_transport_io *io,
                const ub320i_crypto_u8 parameter_high[
                        UB320I_CRYPTO_PARAMETER_COUNT])
{
        ub320i_transport_u16 parameter;
        unsigned int i;
        int ret;

        if (!io || !io->control_in || !parameter_high)
                return -EINVAL;

        for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
                parameter =
                        ((ub320i_transport_u16)parameter_high[i] << 8) |
                        ub320i_crypto_parameter_low_byte(i);
                ret = ub320i_transport_write_crypto_parameter(io,
                                                              parameter);
                if (ret)
                        return ret;
        }

        parameter =
                ((ub320i_transport_u16)parameter_high[
                        UB320I_CRYPTO_PARAMETER_COUNT - 1u] << 8) | 0x1e;
        for (i = 0; i < 4; i++) {
                ret = ub320i_transport_write_crypto_parameter(io,
                                                              parameter);
                if (ret)
                        return ret;
        }

        return 0;
}

#endif /* UB320I_CRYPTO_TRANSPORT_H */
