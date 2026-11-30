/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_tuner.h"

#define MOCK_MAX_REQUESTS 64u

struct mock_tuner {
        struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
        unsigned int request_count;
        unsigned int fail_target_remaining;
        ub320i_transport_u8 fail_target_register;
        unsigned int fail_apply_remaining;
        unsigned int fail_open_remaining;
        unsigned int delay_calls;
        unsigned int delay_total_ms;
        unsigned int last_delay_ms;
};

static int mock_control_in(void *context,
                           const struct ub320i_control_request *request,
                           ub320i_transport_u8 *response,
                           ub320i_transport_u16 response_capacity)
{
        struct mock_tuner *mock = context;
        int fail = 0;

        assert(mock != NULL);
        assert(request != NULL);
        assert(response != NULL);
        assert(request->length <= response_capacity);
        assert(mock->request_count < MOCK_MAX_REQUESTS);

        mock->requests[mock->request_count++] = *request;
        memset(response, 0, response_capacity);

        if (request->request == UB320I_REQ_I2C_WRITE_NO_STOP &&
            request->value == 0x02ee && mock->fail_open_remaining) {
                mock->fail_open_remaining--;
                fail = 1;
        } else if (request->request == UB320I_REQ_I2C_WRITE &&
                   request->value ==
                           (((ub320i_transport_u16)mock->fail_target_register << 8) |
                            0x00c0) &&
                   mock->fail_target_remaining) {
                mock->fail_target_remaining--;
                fail = 1;
        } else if (request->request == UB320I_REQ_I2C_WRITE &&
                   request->value == 0x01ee &&
                   mock->fail_apply_remaining) {
                mock->fail_apply_remaining--;
                fail = 1;
        }

        response[0] = fail ? 0x00 : UB320I_I2C_STATUS_OK;
        return request->length;
}

static void mock_delay_ms(void *context, unsigned int milliseconds)
{
        struct mock_tuner *mock = context;

        assert(mock != NULL);
        mock->delay_calls++;
        mock->delay_total_ms += milliseconds;
        mock->last_delay_ms = milliseconds;
}

static struct ub320i_transport_io mock_io(struct mock_tuner *mock)
{
        const struct ub320i_transport_io io = {
                .context = mock,
                .control_in = mock_control_in,
                .delay_ms = mock_delay_ms,
        };

        return io;
}

static void test_exact_tuner_initialization_sequence(void)
{
        struct mock_tuner mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        unsigned int i;

        assert(ub320i_transport_tuner_initialize(&io) == 0);
        assert(mock.request_count == UB320I_TUNER_INIT_REGISTER_COUNT * 3u);
        assert(mock.delay_calls == 0);

        for (i = 0; i < UB320I_TUNER_INIT_REGISTER_COUNT; i++) {
                const struct ub320i_tuner_init_register *entry =
                        &ub320i_tuner_init_registers[i];
                unsigned int base = i * 3u;

                assert(mock.requests[base].request ==
                       UB320I_REQ_I2C_WRITE_NO_STOP);
                assert(mock.requests[base].value == 0x02ee);
                assert(mock.requests[base].index == 0x0001);

                assert(mock.requests[base + 1u].request ==
                       UB320I_REQ_I2C_WRITE);
                assert(mock.requests[base + 1u].value ==
                       (((ub320i_transport_u16)entry->reg << 8) | 0x00c0));
                assert(mock.requests[base + 1u].index == entry->value);

                assert(mock.requests[base + 2u].request ==
                       UB320I_REQ_I2C_WRITE);
                assert(mock.requests[base + 2u].value == 0x02ee);
                assert(mock.requests[base + 2u].index == 0x0000);
        }
}

static void test_tuner_initialization_stops_after_failed_register(void)
{
        struct mock_tuner mock = {
                .fail_target_remaining = UB320I_RETRY_MAX_ATTEMPTS,
                .fail_target_register = 0x02,
        };
        struct ub320i_transport_io io = mock_io(&mock);

        assert(ub320i_transport_tuner_initialize(&io) == -EREMOTEIO);
        /*
         * Registers 00 and 01 complete (six requests); register 02 then
         * exhausts ten retries, closes the gate, and aborts the block.
         */
        assert(mock.request_count == 18u);
        assert(mock.requests[0].value == 0x02ee);
        assert(mock.requests[1].value == 0x00c0);
        assert(mock.requests[3].value == 0x02ee);
        assert(mock.requests[4].value == 0x01c0);
        assert(mock.requests[6].value == 0x02ee);
        assert(mock.requests[7].value == 0x02c0);
        assert(mock.requests[16].value == 0x02c0);
        assert(mock.requests[17].value == 0x02ee);
        assert(mock.requests[17].index == 0x0000);
        assert(mock.delay_calls == UB320I_RETRY_MAX_ATTEMPTS - 1u);
}

static void test_table_and_frequency_matching(void)
{
        unsigned int i;

        assert(sizeof(ub320i_tuner_channels) /
               sizeof(ub320i_tuner_channels[0]) ==
               UB320I_TUNER_CHANNEL_COUNT);

        for (i = 0; i < UB320I_TUNER_CHANNEL_COUNT; i++) {
                const struct ub320i_tuner_channel *selected = NULL;
                const struct ub320i_tuner_channel *entry =
                        &ub320i_tuner_channels[i];

                assert(entry->channel == 13u + i);
                assert(entry->center_frequency_khz == 473000u + i * 6000u);
                assert(ub320i_tuner_lookup_frequency(
                               entry->center_frequency_khz, &selected) == 0);
                assert(selected == entry);

                selected = NULL;
                assert(ub320i_tuner_lookup_frequency(
                               entry->center_frequency_khz - 1000u,
                               &selected) == 0);
                assert(selected == entry);

                selected = NULL;
                assert(ub320i_tuner_lookup_frequency(
                               entry->center_frequency_khz + 1000u,
                               &selected) == 0);
                assert(selected == entry);
        }

        assert(ub320i_tuner_lookup_frequency(472000u,
                       &(const struct ub320i_tuner_channel *){ NULL }) == 0);
        assert(ub320i_tuner_lookup_frequency(804000u,
                       &(const struct ub320i_tuner_channel *){ NULL }) == 0);
}

static void test_out_of_range_and_invalid_arguments(void)
{
        const struct ub320i_tuner_channel *selected = NULL;

        assert(ub320i_tuner_lookup_frequency(471999u, &selected) == -ERANGE);
        assert(selected == NULL);
        assert(ub320i_tuner_lookup_frequency(804001u, &selected) == -ERANGE);
        assert(selected == NULL);
        assert(ub320i_tuner_lookup_frequency(527000u, NULL) == -EINVAL);
}

static void test_channel_22_programming_sequence(void)
{
        struct mock_tuner mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_tuner_u8 selected_channel = 0;

        assert(ub320i_transport_tuner_set_frequency(
                       &io, 527000u, &selected_channel) == 0);
        assert(selected_channel == 22);
        assert(mock.request_count == 10);

        /* Each selector write is gate-open, target write, gate-close. */
        assert(mock.requests[0].request == UB320I_REQ_I2C_WRITE_NO_STOP);
        assert(mock.requests[0].value == 0x02ee);
        assert(mock.requests[0].index == 0x0001);
        assert(mock.requests[0].length == 2);

        assert(mock.requests[1].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[1].value == 0x05c0);
        assert(mock.requests[1].index == 0x0070);
        assert(mock.requests[1].length == 2);

        assert(mock.requests[2].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[2].value == 0x02ee);
        assert(mock.requests[2].index == 0x0000);

        assert(mock.requests[3].request == UB320I_REQ_I2C_WRITE_NO_STOP);
        assert(mock.requests[4].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[4].value == 0x06c0);
        assert(mock.requests[4].index == 0x0073);
        assert(mock.requests[5].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[5].value == 0x02ee);
        assert(mock.requests[5].index == 0x0000);

        assert(mock.requests[6].request == UB320I_REQ_I2C_WRITE_NO_STOP);
        assert(mock.requests[7].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[7].value == 0x07c0);
        assert(mock.requests[7].index == 0x0070);
        assert(mock.requests[8].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[8].value == 0x02ee);
        assert(mock.requests[8].index == 0x0000);

        /* Apply the new divider with the ungated EE:01=02 write. */
        assert(mock.requests[9].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[9].value == 0x01ee);
        assert(mock.requests[9].index == 0x0002);
        assert(mock.requests[9].length == 2);

        assert(mock.delay_calls == 1);
        assert(mock.delay_total_ms == 30);
        assert(mock.last_delay_ms == 30);
}

static void test_apply_write_failure_preserves_selected_channel(void)
{
        struct mock_tuner mock = {
                .fail_apply_remaining = UB320I_RETRY_MAX_ATTEMPTS,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_tuner_u8 selected_channel = 0xa5;

        assert(ub320i_transport_tuner_set_frequency(
                       &io, 527000u, &selected_channel) == -EREMOTEIO);
        assert(selected_channel == 0xa5);
        assert(mock.request_count == 9u + UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.requests[9].value == 0x01ee);
        assert(mock.requests[9].index == 0x0002);
        assert(mock.requests[mock.request_count - 1u].value == 0x01ee);
        assert(mock.delay_calls == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_total_ms ==
               30u + (UB320I_RETRY_MAX_ATTEMPTS - 1u) *
                     UB320I_RETRY_DELAY_MS);
}

static void test_invalid_frequency_sends_no_requests(void)
{
        struct mock_tuner mock = { 0 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_tuner_u8 selected_channel = 0xa5;

        assert(ub320i_transport_tuner_set_frequency(
                       &io, 471999u, &selected_channel) == -ERANGE);
        assert(mock.request_count == 0);
        assert(mock.delay_calls == 0);
        assert(selected_channel == 0xa5);
}

static void test_gate_closes_after_target_write_failure(void)
{
        struct mock_tuner mock = {
                .fail_target_remaining = UB320I_RETRY_MAX_ATTEMPTS,
                .fail_target_register = 0x05,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_tuner_u8 selected_channel = 0;

        assert(ub320i_transport_tuner_set_frequency(
                       &io, 527000u, &selected_channel) == -EREMOTEIO);

        /* One successful open, ten failed target attempts, then close. */
        assert(mock.request_count == 12);
        assert(mock.requests[0].request == UB320I_REQ_I2C_WRITE_NO_STOP);
        assert(mock.requests[0].value == 0x02ee);
        assert(mock.requests[1].value == 0x05c0);
        assert(mock.requests[10].value == 0x05c0);
        assert(mock.requests[11].request == UB320I_REQ_I2C_WRITE);
        assert(mock.requests[11].value == 0x02ee);
        assert(mock.requests[11].index == 0x0000);

        /* Nine retry gaps; no final 30 ms tune delay after an error. */
        assert(mock.delay_calls == 9);
        assert(mock.delay_total_ms ==
               (UB320I_RETRY_MAX_ATTEMPTS - 1u) * UB320I_RETRY_DELAY_MS);
        assert(mock.last_delay_ms == UB320I_RETRY_DELAY_MS);
}

static void test_gate_open_failure_does_not_write_or_close(void)
{
        struct mock_tuner mock = {
                .fail_open_remaining = UB320I_RETRY_MAX_ATTEMPTS,
        };
        struct ub320i_transport_io io = mock_io(&mock);

        assert(ub320i_transport_tuner_set_frequency(&io, 527000u, NULL) ==
               -EREMOTEIO);
        assert(mock.request_count == UB320I_RETRY_MAX_ATTEMPTS);
        assert(mock.delay_calls == UB320I_RETRY_MAX_ATTEMPTS - 1u);
        assert(mock.requests[0].request == UB320I_REQ_I2C_WRITE_NO_STOP);
        assert(mock.requests[mock.request_count - 1u].request ==
               UB320I_REQ_I2C_WRITE_NO_STOP);
}

int main(void)
{
        test_exact_tuner_initialization_sequence();
        test_tuner_initialization_stops_after_failed_register();
        test_table_and_frequency_matching();
        test_out_of_range_and_invalid_arguments();
        test_channel_22_programming_sequence();
        test_apply_write_failure_preserves_selected_channel();
        test_invalid_frequency_sends_no_requests();
        test_gate_closes_after_target_write_failure();
        test_gate_open_failure_does_not_write_or_close();

        puts("UB320-i tuner frequency tests: PASS");
        return 0;
}
