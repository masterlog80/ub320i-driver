/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_frontend_status.h"

#define MOCK_MAX_REQUESTS 64u

struct mock_frontend {
        struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
        unsigned int request_count;
        unsigned int delay_count;
        unsigned int delay_total_ms;
        ub320i_frontend_u8 registers[256];
        ub320i_frontend_u8 fail_register;
        unsigned int fail_remaining;
};

static int mock_control_in(void *context,
                           const struct ub320i_control_request *request,
                           ub320i_transport_u8 *response,
                           ub320i_transport_u16 response_capacity)
{
        struct mock_frontend *mock = context;
        ub320i_frontend_u8 reg;
        int fail = 0;

        assert(mock != NULL);
        assert(request != NULL);
        assert(response != NULL);
        assert(request->length <= response_capacity);
        assert(mock->request_count < MOCK_MAX_REQUESTS);
        assert(request->request == UB320I_REQ_I2C_READ);
        assert((request->value & 0xffu) == UB320I_FRONTEND_STATUS_ADDRESS);
        assert(request->length == 2);

        mock->requests[mock->request_count++] = *request;
        reg = (ub320i_frontend_u8)(request->value >> 8);
        if (reg == mock->fail_register && mock->fail_remaining) {
                mock->fail_remaining--;
                fail = 1;
        }

        response[0] = fail ? 0 : UB320I_I2C_STATUS_OK;
        response[1] = mock->registers[reg];
        return request->length;
}

static void mock_delay_ms(void *context, unsigned int milliseconds)
{
        struct mock_frontend *mock = context;

        assert(mock != NULL);
        mock->delay_count++;
        mock->delay_total_ms += milliseconds;
}

static struct ub320i_transport_io mock_io(struct mock_frontend *mock)
{
        const struct ub320i_transport_io io = {
                .context = mock,
                .control_in = mock_control_in,
                .delay_ms = mock_delay_ms,
        };

        return io;
}

static void test_lock_indicator_predicate(void)
{
        struct mock_frontend mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        bool locked = false;

        mock.registers[UB320I_FRONTEND_STATUS_LOCK_REGISTER] = 0x0a;
        assert(ub320i_transport_frontend_lock_indicator(&io, 0, &locked) == 0);
        assert(locked);
        assert(mock.request_count == 1);
        assert(mock.requests[0].value == 0x32ee);
        assert(mock.requests[0].index == 0);
        assert(mock.requests[0].length == 2);

        mock.registers[UB320I_FRONTEND_STATUS_LOCK_REGISTER] = 0x02;
        assert(ub320i_transport_frontend_lock_indicator(&io, 0, &locked) == 0);
        assert(!locked);
        assert(mock.request_count == 2);

        assert(ub320i_transport_frontend_lock_indicator(&io, 1, &locked) == 0);
        assert(!locked);
        assert(mock.request_count == 2);
}

static void test_lock_indicator_read_failure(void)
{
        struct mock_frontend mock = {
                .fail_register = UB320I_FRONTEND_STATUS_LOCK_REGISTER,
                .fail_remaining = UB320I_RETRY_MAX_ATTEMPTS,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        bool locked = true;

        assert(ub320i_transport_frontend_lock_indicator(&io, 0, &locked) ==
               -EREMOTEIO);
        assert(!locked);
        assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1u);
        assert(mock.delay_total_ms ==
               (UB320I_RETRY_MAX_ATTEMPTS - 1u) * UB320I_RETRY_DELAY_MS);
}

static void test_quality_lookup_mode0_boundaries(void)
{
        assert(ub320i_frontend_quality_from_raw(false, 0x31) == 100);
        assert(ub320i_frontend_quality_from_raw(false, 0x32) == 0x58);
        assert(ub320i_frontend_quality_from_raw(false, 0x36) == 0x58);
        assert(ub320i_frontend_quality_from_raw(false, 0x37) == 0x52);
        assert(ub320i_frontend_quality_from_raw(false, 0xbc) == 0x02);
        assert(ub320i_frontend_quality_from_raw(false, 0xbd) == 0);
        assert(ub320i_frontend_quality_from_raw(false, 0x3e) == 0x46);
}

static void test_quality_lookup_mode1_boundaries(void)
{
        assert(ub320i_frontend_quality_from_raw(true, 0x20) == 100);
        assert(ub320i_frontend_quality_from_raw(true, 0x21) == 0x58);
        assert(ub320i_frontend_quality_from_raw(true, 0x23) == 0x58);
        assert(ub320i_frontend_quality_from_raw(true, 0x24) == 0x52);
        assert(ub320i_frontend_quality_from_raw(true, 0x39) == 0x05);
        assert(ub320i_frontend_quality_from_raw(true, 0x3a) == 0);
}

static void test_quality_to_dvb_snr_scale(void)
{
        assert(ub320i_frontend_quality_to_snr(0) == 0);
        assert(ub320i_frontend_quality_to_snr(50) == 32767);
        assert(ub320i_frontend_quality_to_snr(100) == 65535);
        assert(ub320i_frontend_quality_to_snr(255) == 65535);
}

static void test_quality_reads_exact_register_order(void)
{
        struct mock_frontend mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_frontend_u8 quality = 0xff;
        static const ub320i_frontend_u8 expected[] = {
                0x32, 0x20, 0x21, 0x22, 0xd8, 0xd9,
        };
        unsigned int i;

        mock.registers[0x32] = 0x0a;
        mock.registers[0x20] = 0xaa;
        mock.registers[0x21] = 0x00;
        mock.registers[0x22] = 0xcc;
        mock.registers[0xd8] = 0xfc; /* Only low two bits are used. */
        mock.registers[0xd9] = 0x32;

        assert(ub320i_transport_frontend_read_quality(&io, 0, &quality) == 0);
        assert(quality == 0x58);
        assert(mock.request_count == sizeof(expected));
        for (i = 0; i < sizeof(expected); i++) {
                assert((mock.requests[i].value >> 8) == expected[i]);
                assert((mock.requests[i].value & 0xffu) ==
                       UB320I_FRONTEND_STATUS_ADDRESS);
        }
}

static void test_quality_mode_bit_and_channel_gate(void)
{
        struct mock_frontend mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_frontend_u8 quality = 0xff;

        mock.registers[0x32] = 0x0a;
        mock.registers[0x21] = 0x04;
        mock.registers[0xd8] = 0xfc;
        mock.registers[0xd9] = 0x21;
        assert(ub320i_transport_frontend_read_quality(&io, 0, &quality) == 0);
        assert(quality == 0x58);
        assert(mock.request_count == 6);

        mock.request_count = 0;
        quality = 0xff;
        assert(ub320i_transport_frontend_read_quality(&io, 1, &quality) == 0);
        assert(quality == 0);
        assert(mock.request_count == 0);
}

static void test_quality_zero_when_not_locked(void)
{
        struct mock_frontend mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_frontend_u8 quality = 0xff;

        mock.registers[0x32] = 0x08;
        assert(ub320i_transport_frontend_read_quality(&io, 0, &quality) == 0);
        assert(quality == 0);
        assert(mock.request_count == 1);
}

static void test_quality_read_error_preserves_output(void)
{
        struct mock_frontend mock = {
                .fail_register = UB320I_FRONTEND_STATUS_QUALITY_HIGH_REGISTER,
                .fail_remaining = UB320I_RETRY_MAX_ATTEMPTS,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_frontend_u8 quality = 0xa5;

        mock.registers[0x32] = 0x0a;
        assert(ub320i_transport_frontend_read_quality(&io, 0, &quality) ==
               -EREMOTEIO);
        assert(quality == 0xa5);
        assert(mock.request_count == 4u + UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_count == UB320I_RETRY_MAX_ATTEMPTS - 1u);
}

int main(void)
{
        test_quality_to_dvb_snr_scale();
        test_lock_indicator_predicate();
        test_lock_indicator_read_failure();
        test_quality_lookup_mode0_boundaries();
        test_quality_lookup_mode1_boundaries();
        test_quality_reads_exact_register_order();
        test_quality_mode_bit_and_channel_gate();
        test_quality_zero_when_not_locked();
        test_quality_read_error_preserves_output();
        puts("UB320-i frontend status tests: PASS");
        return 0;
}
