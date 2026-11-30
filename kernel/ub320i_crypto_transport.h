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
#include <linux/types.h>

#include "ub320i_crypto_session.h"
#include "ub320i_transport.h"

static inline int
ub320i_transport_write_crypto_parameter(
                const struct ub320i_transport_io *io, u16 parameter)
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
 * Program the 16 session parameters, then repeat the final parameter four
 * times exactly as observed in the Windows USBPcap capture. Abort at the
 * first transport/status error. This function is not called by probe.
 */
static inline int
ub320i_transport_program_crypto_parameters(
                const struct ub320i_transport_io *io,
                const struct ub320i_crypto_session *session)
{
        u16 parameter;
        unsigned int i;
        int ret;

        if (!io || !io->control_in || !session || !session->initialized)
                return -EINVAL;

        for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
                ret = ub320i_crypto_session_parameter(session, i,
                                                      &parameter);
                if (ret)
                        return ret;
                ret = ub320i_transport_write_crypto_parameter(io,
                                                              parameter);
                if (ret)
                        return ret;
        }

        ret = ub320i_crypto_session_repeat_parameter(session, &parameter);
        if (ret)
                return ret;

        for (i = 0; i < 4; i++) {
                ret = ub320i_transport_write_crypto_parameter(io,
                                                              parameter);
                if (ret)
                        return ret;
        }

        return 0;
}

#endif /* UB320I_CRYPTO_TRANSPORT_H */
