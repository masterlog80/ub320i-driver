/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_pid_list_property.h"

static void test_decode_and_zero_fill(void)
{
        const ub320i_pid_list_u8 payload[] = {
                0x34, 0x12, 0xcd, 0xab, 0xff, 0xff
        };
        struct ub320i_pid_list_property property;
        unsigned int i;

        memset(&property, 0xa5, sizeof(property));
        assert(ub320i_pid_list_property_parse(
                payload, sizeof(payload), &property) == 0);
        assert(property.count == 3);
        assert(property.pids[0] == 0x1234u);
        assert(property.pids[1] == 0xabcdu);
        /* Unlike selector 2, selector 1 does not mask to 13 bits. */
        assert(property.pids[2] == 0xffffu);
        for (i = 3; i < UB320I_PID_LIST_PROPERTY_MAX_ENTRIES; i++)
                assert(property.pids[i] == 0);
}

static void test_full_32_entry_payload(void)
{
        ub320i_pid_list_u8 payload[UB320I_PID_LIST_PROPERTY_MAX_BYTES];
        struct ub320i_pid_list_property property;
        unsigned int i;

        for (i = 0; i < UB320I_PID_LIST_PROPERTY_MAX_ENTRIES; i++) {
                payload[i * 2u] = (ub320i_pid_list_u8)i;
                payload[i * 2u + 1u] = (ub320i_pid_list_u8)(0x80u + i);
        }

        assert(ub320i_pid_list_property_parse(
                payload, sizeof(payload), &property) == 0);
        assert(property.count == UB320I_PID_LIST_PROPERTY_MAX_ENTRIES);
        for (i = 0; i < UB320I_PID_LIST_PROPERTY_MAX_ENTRIES; i++)
                assert(property.pids[i] == (ub320i_pid_list_u16)(
                        i | ((0x80u + i) << 8)));
}

static void test_empty_nonnull_payload(void)
{
        const ub320i_pid_list_u8 empty_payload = 0;
        struct ub320i_pid_list_property property;
        unsigned int i;

        assert(ub320i_pid_list_property_parse(
                &empty_payload, 0, &property) == 0);
        assert(property.count == 0);
        for (i = 0; i < UB320I_PID_LIST_PROPERTY_MAX_ENTRIES; i++)
                assert(property.pids[i] == 0);
}

static void test_invalid_inputs_leave_output_unchanged(void)
{
        ub320i_pid_list_u8 payload[UB320I_PID_LIST_PROPERTY_MAX_BYTES + 2u] = { 0 };
        struct ub320i_pid_list_property property;
        struct ub320i_pid_list_property before;

        memset(&property, 0xa5, sizeof(property));
        before = property;

        assert(ub320i_pid_list_property_parse(
                NULL, 0, &property) == -EINVAL);
        assert(memcmp(&property, &before, sizeof(property)) == 0);

        assert(ub320i_pid_list_property_parse(
                payload, 1, &property) == -EINVAL);
        assert(memcmp(&property, &before, sizeof(property)) == 0);

        assert(ub320i_pid_list_property_parse(
                payload, sizeof(payload), &property) == -E2BIG);
        assert(memcmp(&property, &before, sizeof(property)) == 0);

        assert(ub320i_pid_list_property_parse(
                payload, 0, NULL) == -EINVAL);
}

int main(void)
{
        test_decode_and_zero_fill();
        test_full_32_entry_payload();
        test_empty_nonnull_payload();
        test_invalid_inputs_leave_output_unchanged();

        puts("UB320-i PID-list property parser tests: PASS");
        return 0;
}
