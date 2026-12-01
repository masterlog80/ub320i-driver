/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_DVB_FRONTEND_H
#define UB320I_DVB_FRONTEND_H

/*
 * Public DVB-core frontend integration for the single-channel UB320-i.
 *
 * Registration is intentionally not called from USB probe. The caller must
 * first complete the device-specific startup sequence and provide a live
 * transport context. Tuning/status callbacks issue USB control transfers only
 * when userspace asks the DVB frontend to tune or query status.
 */
#ifdef __KERNEL__
#include <linux/compiler.h>
#include <linux/errno.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/types.h>
#include <media/dvb_frontend.h>
#include <media/dvbdev.h>

#include "ub320i_frontend_status.h"
#include "ub320i_tuner.h"

struct ub320i_dvb_frontend {
        struct dvb_frontend frontend;
        struct ub320i_transport_io transport;
        struct mutex *control_lock;
        bool registered;
        bool disconnected;
};

static inline struct ub320i_dvb_frontend *
ub320i_dvb_frontend_from_fe(struct dvb_frontend *fe)
{
        return fe ? fe->demodulator_priv : NULL;
}

static inline int
ub320i_dvb_set_frontend(struct dvb_frontend *fe)
{
        struct ub320i_dvb_frontend *state =
                ub320i_dvb_frontend_from_fe(fe);
        ub320i_tuner_u32 frequency_khz;

        int ret;

        if (!state || !state->control_lock)
                return -EINVAL;
        if (READ_ONCE(state->disconnected))
                return -ESHUTDOWN;

        frequency_khz = fe->dtv_property_cache.frequency / 1000u;
        mutex_lock(state->control_lock);
        if (READ_ONCE(state->disconnected)) {
                mutex_unlock(state->control_lock);
                return -ESHUTDOWN;
        }
        ret = ub320i_transport_tuner_set_frequency(
                &state->transport, frequency_khz, NULL);
        mutex_unlock(state->control_lock);
        return ret;
}

static inline int
ub320i_dvb_read_status(struct dvb_frontend *fe, enum fe_status *status)
{
        struct ub320i_dvb_frontend *state =
                ub320i_dvb_frontend_from_fe(fe);
        bool locked;
        int ret;

        if (!state || !state->control_lock || !status)
                return -EINVAL;
        if (READ_ONCE(state->disconnected))
                return -ESHUTDOWN;

        *status = 0;
        mutex_lock(state->control_lock);
        if (READ_ONCE(state->disconnected)) {
                mutex_unlock(state->control_lock);
                return -ESHUTDOWN;
        }
        ret = ub320i_transport_frontend_lock_indicator(
                &state->transport, 0, &locked);
        mutex_unlock(state->control_lock);
        if (ret)
                return ret;

        /*
         * Windows BDA exposes this same predicate for both SignalPresent
         * (property ID 2) and SignalLocked (property ID 3).
         */
        if (locked)
                *status = FE_HAS_SIGNAL | FE_HAS_LOCK;

        return 0;
}

static inline int
ub320i_dvb_read_snr(struct dvb_frontend *fe, u16 *snr)
{
        struct ub320i_dvb_frontend *state =
                ub320i_dvb_frontend_from_fe(fe);
        ub320i_frontend_u8 quality;
        int ret;

        if (!state || !state->control_lock || !snr)
                return -EINVAL;
        if (READ_ONCE(state->disconnected))
                return -ESHUTDOWN;

        mutex_lock(state->control_lock);
        if (READ_ONCE(state->disconnected)) {
                mutex_unlock(state->control_lock);
                return -ESHUTDOWN;
        }
        ret = ub320i_transport_frontend_read_quality(
                &state->transport, 0, &quality);
        mutex_unlock(state->control_lock);
        if (ret)
                return ret;

        /* BDA reports a 0..100 quality percentage; DVB SNR is relative. */
        *snr = ub320i_frontend_quality_to_snr(quality);
        return 0;
}

static inline int
ub320i_dvb_tune(struct dvb_frontend *fe, bool re_tune,
                unsigned int mode_flags, unsigned int *delay,
                enum fe_status *status)
{
        int ret;

        if (delay)
                *delay = msecs_to_jiffies(100);

        if (re_tune) {
                ret = ub320i_dvb_set_frontend(fe);
                if (ret)
                        return ret;
        }

        if (status && !(mode_flags & FE_TUNE_MODE_ONESHOT))
                return ub320i_dvb_read_status(fe, status);

        return 0;
}

static inline enum dvbfe_algo
ub320i_dvb_get_frontend_algo(struct dvb_frontend *fe)
{
        (void)fe;
        return DVBFE_ALGO_HW;
}

static const struct dvb_frontend_ops ub320i_dvb_frontend_ops = {
        .info = {
                .name = "KWorld UB320-i ISDB-T",
                .frequency_min_hz = 473000000u,
                .frequency_max_hz = 803000000u,
                .frequency_stepsize_hz = 6000000u,
                .frequency_tolerance_hz = 1000000u,
                .caps = 0,
        },
        .delsys = { SYS_ISDBT },
        .set_frontend = ub320i_dvb_set_frontend,
        .read_status = ub320i_dvb_read_status,
        .read_snr = ub320i_dvb_read_snr,
        .tune = ub320i_dvb_tune,
        .get_frontend_algo = ub320i_dvb_get_frontend_algo,
};

/* Startup is a caller precondition; this function itself sends no USB I/O. */
static inline int
ub320i_dvb_frontend_register(struct ub320i_dvb_frontend *state,
                             struct dvb_adapter *adapter,
                             const struct ub320i_transport_io *transport,
                             struct mutex *control_lock)
{
        int ret;

        if (!state || !adapter || !transport || !transport->control_in ||
            !transport->delay_ms || !control_lock)
                return -EINVAL;

        memset(state, 0, sizeof(*state));
        state->transport = *transport;
        state->control_lock = control_lock;
        state->frontend.ops = ub320i_dvb_frontend_ops;
        state->frontend.demodulator_priv = state;

        ret = dvb_register_frontend(adapter, &state->frontend);
        if (ret) {
                memzero_explicit(state, sizeof(*state));
                return ret;
        }

        state->registered = true;
        return 0;
}

/* Prevent new frontend USB operations once the USB interface disconnects. */
static inline void
ub320i_dvb_frontend_mark_disconnected(struct ub320i_dvb_frontend *state)
{
        if (!state)
                return;

        /*
         * Serialize with in-flight tune/status operations. Once this returns,
         * no frontend callback can still be using the borrowed USB transport.
         */
        if (state->control_lock)
                mutex_lock(state->control_lock);
        WRITE_ONCE(state->disconnected, true);
        if (state->control_lock)
                mutex_unlock(state->control_lock);
}

/* Caller-owned state; unregister before freeing its transport context. */
static inline int
ub320i_dvb_frontend_unregister(struct ub320i_dvb_frontend *state)
{
        int ret;

        if (!state)
                return -EINVAL;
        if (!state->registered)
                return 0;

        ret = dvb_unregister_frontend(&state->frontend);
        if (ret)
                return ret;

        dvb_frontend_detach(&state->frontend);
        state->registered = false;
        return 0;
}

#endif /* __KERNEL__ */

#endif /* UB320I_DVB_FRONTEND_H */
