/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "../kernel/ub320i_dvb_gate.h"

static int gate(bool enabled, bool registered, bool startup, bool config,
                bool session, unsigned int type)
{
        return ub320i_dvb_registration_gate(enabled, registered, startup,
                                            config, session,
                                            (ub320i_dvb_gate_u8)type);
}

int main(void)
{
        assert(gate(false, false, false, false, false, 0x11) == -EOPNOTSUPP);
        assert(gate(true, true, true, true, true, 0x11) == -EALREADY);
        assert(gate(true, false, false, true, true, 0x11) == -EAGAIN);
        assert(gate(true, false, true, false, true, 0x11) == -EAGAIN);
        assert(gate(true, false, true, true, false, 0x11) == -ENOKEY);
        assert(gate(true, false, true, true, true, 0x16) == -EOPNOTSUPP);
        assert(gate(true, false, true, true, true, 0x11) == 0);
        puts("UB320-i experimental DVB registration gate tests: PASS");
        return 0;
}
