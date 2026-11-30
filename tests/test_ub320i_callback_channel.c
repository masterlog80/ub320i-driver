/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdio.h>

#include "../kernel/ub320i_callback_channel.h"

_Static_assert(sizeof(struct ub320i_callback_channel_state) ==
               UB320I_CALLBACK_CHANNEL_STRIDE,
               "callback channel stride mismatch");
_Static_assert(offsetof(struct ub320i_callback_channel_state, active_marker) ==
               UB320I_CALLBACK_CHANNEL_ACTIVE_OFFSET,
               "active marker offset mismatch");
_Static_assert(offsetof(struct ub320i_callback_channel_state, state) ==
               UB320I_CALLBACK_CHANNEL_STATE_OFFSET,
               "state offset mismatch");
_Static_assert(offsetof(struct ub320i_callback_channel_state, producer_counter) ==
               UB320I_CALLBACK_CHANNEL_PRODUCER_OFFSET,
               "producer counter offset mismatch");
_Static_assert(offsetof(struct ub320i_callback_channel_state, consumer_counter) ==
               UB320I_CALLBACK_CHANNEL_CONSUMER_OFFSET,
               "consumer counter offset mismatch");
_Static_assert(offsetof(struct ub320i_callback_channel_state, snapshot) ==
               UB320I_CALLBACK_CHANNEL_SNAPSHOT_OFFSET,
               "snapshot offset mismatch");
_Static_assert(offsetof(struct ub320i_callback_channel_state, buffered) ==
               UB320I_CALLBACK_CHANNEL_BUFFER_OFFSET,
               "buffer offset mismatch");
_Static_assert(sizeof(((struct ub320i_callback_channel_state *)0)->snapshot) ==
               UB320I_CALLBACK_CHANNEL_SNAPSHOT_SIZE,
               "snapshot size mismatch");
_Static_assert(sizeof(((struct ub320i_callback_channel_state *)0)->buffered) ==
               UB320I_CALLBACK_CHANNEL_BUFFER_SIZE,
               "buffer size mismatch");

int main(void)
{
        puts("UB320-i callback channel layout tests: PASS");
        return 0;
}
