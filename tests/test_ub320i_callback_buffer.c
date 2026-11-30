/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_callback_buffer.h"

static void test_copy_and_exact_overlay_order(void)
{
        ub320i_callback_u8 source[UB320I_CALLBACK_BUFFERED_RESULT_MAX];
        ub320i_callback_u8 destination[UB320I_CALLBACK_BUFFERED_RESULT_MAX];
        ub320i_callback_u32 copied_length = 0xdeadbeefu;
        unsigned int i;

        for (i = 0; i < sizeof(source); i++)
                source[i] = (ub320i_callback_u8)(i + 0x30u);
        memset(destination, 0xa5, sizeof(destination));

        assert(ub320i_callback_buffered_result_copy(
                destination, sizeof(destination), source, sizeof(source),
                0x00, 0x20, 0xd4, 0xe3, 64, &copied_length) == 0);
        assert(copied_length == 35);

        /* First copy the source slice, then overlay caller bytes +1..+4. */
        assert(destination[0] == source[0]);
        assert(destination[1] == 0x20); /* extension +0x40C */
        assert(destination[2] == 0x00); /* extension +0x40B */
        assert(destination[3] == 0xe3); /* extension +0x40E */
        assert(destination[4] == 0xd4); /* extension +0x40D */
        assert(destination[5] == source[5]);
        assert(destination[34] == source[34]);
}

static void test_short_copy_still_requires_five_overlay_bytes(void)
{
        ub320i_callback_u8 source[2] = { 0x11, 0x22 };
        ub320i_callback_u8 destination[5] = { 0 };
        ub320i_callback_u32 copied_length = 99;

        assert(ub320i_callback_buffered_result_copy(
                destination, sizeof(destination), source, sizeof(source),
                0x00, 0x00, 0xdd, 0xee, 2, &copied_length) == 0);
        assert(copied_length == 2);
        assert(destination[0] == 0x11);
        assert(destination[1] == 0x00);
        assert(destination[2] == 0x00);
        assert(destination[3] == 0xee);
        assert(destination[4] == 0xdd);
}

static void test_zero_length_still_writes_overlay(void)
{
        ub320i_callback_u8 destination[5] = { 0 };
        ub320i_callback_u32 copied_length = 99;

        assert(ub320i_callback_buffered_result_copy(
                destination, sizeof(destination), NULL, 0,
                0x00, 0x00, 0x44, 0x55, 0, &copied_length) == 0);
        assert(copied_length == 0);
        assert(destination[1] == 0x00);
        assert(destination[2] == 0x00);
        assert(destination[3] == 0x55);
        assert(destination[4] == 0x44);
}

static void test_overlapping_source_and_destination(void)
{
        ub320i_callback_u8 buffer[16];
        ub320i_callback_u32 copied_length = 0;
        unsigned int i;

        for (i = 0; i < sizeof(buffer); i++)
                buffer[i] = (ub320i_callback_u8)(0x10u + i);

        /* Destination starts inside the source range: memmove is required. */
        assert(ub320i_callback_buffered_result_copy(
                buffer + 2, sizeof(buffer) - 2, buffer, sizeof(buffer),
                0x00, 0x07, 0xd4, 0xe3, 10, &copied_length) == 0);
        assert(copied_length == 10);
        assert(buffer[2] == 0x10);
        assert(buffer[3] == 0x07);
        assert(buffer[4] == 0x00);
        assert(buffer[5] == 0xe3);
        assert(buffer[6] == 0xd4);
        assert(buffer[7] == 0x15);
        assert(buffer[11] == 0x19);
}

static void test_channel_layout_adapter(void)
{
        struct ub320i_callback_channel_state channel;
        ub320i_callback_u8 destination[16] = { 0 };
        ub320i_callback_u32 copied_length = 0;
        unsigned int i;

        memset(&channel, 0, sizeof(channel));
        for (i = 0; i < sizeof(channel.buffered); i++)
                channel.buffered[i] = (ub320i_callback_u8)(0x20u + i);
        channel.buffered[1] = 0x00;
        channel.buffered[2] = 0x07;
        channel.buffered[3] = 0xd4;
        channel.buffered[4] = 0xe3;

        assert(ub320i_callback_channel_buffered_result_copy(
                destination, sizeof(destination), &channel, 10,
                &copied_length) == 0);
        assert(copied_length == 10);
        assert(destination[0] == 0x20);
        assert(destination[1] == 0x07);
        assert(destination[2] == 0x00);
        assert(destination[3] == 0xe3);
        assert(destination[4] == 0xd4);
        assert(destination[5] == 0x25);

        copied_length = 0x12345678u;
        assert(ub320i_callback_channel_buffered_result_copy(
                destination, sizeof(destination), NULL, 10,
                &copied_length) == -EINVAL);
        assert(copied_length == 0x12345678u);
}

static void test_invalid_capacities_leave_outputs_unchanged(void)
{
        ub320i_callback_u8 source[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
        ub320i_callback_u8 destination[UB320I_CALLBACK_BUFFERED_RESULT_MAX];
        ub320i_callback_u8 before[UB320I_CALLBACK_BUFFERED_RESULT_MAX];
        ub320i_callback_u32 copied_length = 0x12345678u;

        memset(destination, 0xa5, sizeof(destination));
        memcpy(before, destination, sizeof(before));

        /* Overlay needs five bytes even when the requested copy is tiny. */
        assert(ub320i_callback_buffered_result_copy(
                destination, 4, source, sizeof(source),
                0, 0, 0, 0, 1, &copied_length) == -EMSGSIZE);
        assert(memcmp(destination, before, sizeof(before)) == 0);
        assert(copied_length == 0x12345678u);

        /* Destination must also hold the entire capped copy. */
        assert(ub320i_callback_buffered_result_copy(
                destination, 8, source, sizeof(source),
                0, 0x20, 0, 0, 100, &copied_length) == -EMSGSIZE);
        assert(memcmp(destination, before, sizeof(before)) == 0);
        assert(copied_length == 0x12345678u);

        /* Source capacity must cover the complete copy. */
        assert(ub320i_callback_buffered_result_copy(
                destination, sizeof(destination), source, 4,
                0, 0x20, 0, 0, 100, &copied_length) == -EMSGSIZE);
        assert(memcmp(destination, before, sizeof(before)) == 0);
        assert(copied_length == 0x12345678u);
}

static void test_invalid_pointers(void)
{
        ub320i_callback_u8 source[8] = { 0 };
        ub320i_callback_u8 destination[8] = { 0 };
        ub320i_callback_u32 copied_length = 7;

        assert(ub320i_callback_buffered_result_copy(
                NULL, sizeof(destination), source, sizeof(source),
                0, 0, 0, 0, 8, &copied_length) == -EINVAL);
        assert(ub320i_callback_buffered_result_copy(
                destination, sizeof(destination), source, sizeof(source),
                0, 0, 0, 0, 8, NULL) == -EINVAL);
}

int main(void)
{
        test_copy_and_exact_overlay_order();
        test_short_copy_still_requires_five_overlay_bytes();
        test_zero_length_still_writes_overlay();
        test_overlapping_source_and_destination();
        test_channel_layout_adapter();
        test_invalid_capacities_leave_outputs_unchanged();
        test_invalid_pointers();

        puts("UB320-i callback buffered copy tests: PASS");
        return 0;
}
