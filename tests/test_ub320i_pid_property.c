/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_pid_property.h"

static void put_le32(ub320i_pid_property_u8 payload[8],
                     ub320i_pid_property_u32 value)
{
        payload[4] = (ub320i_pid_property_u8)value;
        payload[5] = (ub320i_pid_property_u8)(value >> 8);
        payload[6] = (ub320i_pid_property_u8)(value >> 16);
        payload[7] = (ub320i_pid_property_u8)(value >> 24);
}

static void test_payload_field_extraction(void)
{
        const ub320i_pid_property_u8 payload[8] = {
                0x34, 0xf2, 0xa5, 0x5a, 0x2c, 0x01, 0x00, 0x00
        };
        struct ub320i_single_pid_property property;

        assert(ub320i_single_pid_property_parse(
                payload, sizeof(payload), &property) == 0);
        assert(property.pid == (0xf234u & UB320I_SINGLE_PID_MASK));
        assert(property.opaque_byte_2 == 0xa5);
        assert(property.reserved_byte_3 == 0x5a);
        assert(property.raw_value == 300u);
        assert(property.bounded_value == 40u);
}

static void test_vendor_rounding_boundaries(void)
{
        static const struct {
                ub320i_pid_property_u32 input;
                ub320i_pid_property_u32 expected;
        } vectors[] = {
                { 0u, 1u },
                { 1u, 1u },
                { 4u, 1u },
                { 5u, 1u },
                { 6u, 2u },
                { 9u, 2u },
                { 10u, 2u },
                { 11u, 3u },
                { 195u, 39u },
                { 196u, 40u },
                { 199u, 40u },
                { 200u, 40u },
                { 201u, 40u },
                { 0xffffffffu, 40u },
        };
        ub320i_pid_property_u8 payload[8] = { 0 };
        struct ub320i_single_pid_property property;
        unsigned int i;

        for (i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
                memset(payload, 0, sizeof(payload));
                put_le32(payload, vectors[i].input);
                assert(ub320i_single_pid_property_parse(
                        payload, sizeof(payload), &property) == 0);
                assert(property.raw_value == vectors[i].input);
                assert(property.bounded_value == vectors[i].expected);
        }
}

static void test_pid_masking_and_byte_order(void)
{
        ub320i_pid_property_u8 payload[8] = {
                0xff, 0xff, 0x12, 0x34, 0, 0, 0, 0
        };
        struct ub320i_single_pid_property property;

        assert(ub320i_single_pid_property_parse(
                payload, sizeof(payload), &property) == 0);
        assert(property.pid == 0x1fffu);
        assert(property.opaque_byte_2 == 0x12);
        assert(property.reserved_byte_3 == 0x34);

        payload[0] = 0x23;
        payload[1] = 0x01;
        assert(ub320i_single_pid_property_parse(
                payload, sizeof(payload), &property) == 0);
        assert(property.pid == 0x0123u);
}

static void test_invalid_input_does_not_modify_output(void)
{
        ub320i_pid_property_u8 payload[8] = { 0 };
        struct ub320i_single_pid_property property;
        struct ub320i_single_pid_property before;

        memset(&property, 0xa5, sizeof(property));
        before = property;

        assert(ub320i_single_pid_property_parse(
                NULL, sizeof(payload), &property) == -EINVAL);
        assert(memcmp(&property, &before, sizeof(property)) == 0);
        assert(ub320i_single_pid_property_parse(
                payload, sizeof(payload) - 1u, &property) == -EINVAL);
        assert(memcmp(&property, &before, sizeof(property)) == 0);
        assert(ub320i_single_pid_property_parse(
                payload, sizeof(payload) + 1u, &property) == -EINVAL);
        assert(memcmp(&property, &before, sizeof(property)) == 0);
        assert(ub320i_single_pid_property_parse(
                payload, sizeof(payload), NULL) == -EINVAL);
}

int main(void)
{
        test_payload_field_extraction();
        test_vendor_rounding_boundaries();
        test_pid_masking_and_byte_order();
        test_invalid_input_does_not_modify_output();

        puts("UB320-i single-PID property parser tests: PASS");
        return 0;
}
