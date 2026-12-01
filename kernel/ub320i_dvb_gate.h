/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_DVB_GATE_H
#define UB320I_DVB_GATE_H

/* Shared, host-testable guard for the experimental type-0x11 DVB path. */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_dvb_gate_u8;
#else
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t ub320i_dvb_gate_u8;
#endif

#define UB320I_DVB_GATE_DEVICE_TYPE_11 0x11u

static inline int
ub320i_dvb_registration_gate(bool enabled,
                             bool already_registered,
                             bool startup_complete,
                             bool config_valid,
                             bool session_ready,
                             ub320i_dvb_gate_u8 device_type)
{
        if (!enabled)
                return -EOPNOTSUPP;
        if (already_registered)
                return -EALREADY;
        if (!startup_complete || !config_valid)
                return -EAGAIN;
        if (!session_ready)
                return -ENOKEY;
        if (device_type != UB320I_DVB_GATE_DEVICE_TYPE_11)
                return -EOPNOTSUPP;
        return 0;
}

#endif /* UB320I_DVB_GATE_H */
