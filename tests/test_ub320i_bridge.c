/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_bridge.h"

#define MOCK_MAX_REQUESTS 32u
#define MOCK_RESPONSE_MAX 66u

struct mock_bridge {
        struct ub320i_control_request requests[MOCK_MAX_REQUESTS];
        unsigned int request_count;
        ub320i_transport_u8 registers[0x46];
        ub320i_transport_u8 response_status;
        ub320i_transport_u8 channel_status;
        ub320i_transport_u8 opaque_response;
        unsigned int fail_read;
        unsigned int fail_write;
        unsigned int fail_opaque;
};

static int mock_control_in(void *context,
                           const struct ub320i_control_request *request,
                           ub320i_transport_u8 *response,
                           ub320i_transport_u16 response_capacity)
{
        struct mock_bridge *mock = context;
        ub320i_transport_u8 reg;
        unsigned int i;

        assert(mock != NULL);
        assert(request != NULL);
        assert(response != NULL);
        assert(request->length <= response_capacity);
        assert(mock->request_count < MOCK_MAX_REQUESTS);
        mock->requests[mock->request_count++] = *request;
        memset(response, 0, response_capacity);

        if (request->request == UB320I_BRIDGE_REQ_READ) {
                reg = (ub320i_transport_u8)(request->value & 0xffu);
                response[0] = mock->fail_read ? 0x00 :
                              mock->response_status;
                for (i = 0; i + 1u < request->length; i++) {
                        if ((unsigned int)reg + i <
                            sizeof(mock->registers))
                                response[i + 1u] =
                                        mock->registers[reg + i];
                }
                return request->length;
        }

        if (request->request == UB320I_BRIDGE_REQ_WRITE) {
                reg = (ub320i_transport_u8)(request->value & 0xffu);
                response[0] = mock->fail_write ? 0x00 :
                              mock->response_status;
                if (!mock->fail_write && reg < sizeof(mock->registers)) {
                        mock->registers[reg] =
                                (ub320i_transport_u8)(request->value >> 8);
                        if (request->length > 2 && reg + 1u <
                            sizeof(mock->registers))
                                mock->registers[reg + 1u] =
                                        (ub320i_transport_u8)(
                                                request->index & 0xffu);
                        if (request->length > 3 && reg + 2u <
                            sizeof(mock->registers))
                                mock->registers[reg + 2u] =
                                        (ub320i_transport_u8)(
                                                request->index >> 8);
                }
                return request->length;
        }

        if (request->request == UB320I_BRIDGE_REQ_OPAQUE_0A ||
            request->request == UB320I_BRIDGE_REQ_OPAQUE_12) {
                if (mock->fail_opaque)
                        return -EIO;
                response[0] = mock->opaque_response;
        } else {
                response[0] = mock->channel_status;
        }
        return request->length;
}

static struct ub320i_transport_io mock_io(struct mock_bridge *mock)
{
        const struct ub320i_transport_io io = {
                .context = mock,
                .control_in = mock_control_in,
                .delay_ms = NULL,
        };

        return io;
}

static void test_bridge_read_builder(void)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 setup[8];

        assert(ub320i_bridge_build_read_request(&request, 0x40, 1) == 0);
        assert(request.request == 0x04);
        assert(request.value == 0x0040);
        assert(request.index == 0);
        assert(request.length == 2);
        ub320i_serialize_request(&request, setup);
        assert(memcmp(setup, (ub320i_transport_u8[]){
                0xc0, 0x04, 0x40, 0x00, 0x00, 0x00, 0x02, 0x00
        }, sizeof(setup)) == 0);

        assert(ub320i_bridge_build_read_request(&request, 0x40, 0) ==
               -EINVAL);
        assert(ub320i_bridge_build_read_request(&request, 0x40, 4) ==
               -EINVAL);
        assert(ub320i_bridge_build_read_request(NULL, 0x40, 1) ==
               -EINVAL);
}

static void test_bridge_write_builder_packing(void)
{
        struct ub320i_control_request request;
        const ub320i_transport_u8 word[] = { 0x1f, 0xff };
        const ub320i_transport_u8 three[] = { 0x12, 0x34, 0x56 };

        assert(ub320i_bridge_build_write_request(&request, 0x41, word, 2) ==
               0);
        assert(request.request == 0x05);
        assert(request.value == 0x1f41);
        assert(request.index == 0x00ff);
        assert(request.length == 3);

        assert(ub320i_bridge_build_write_request(&request, 0x22, three, 3) ==
               0);
        assert(request.value == 0x1222);
        assert(request.index == 0x5634);
        assert(request.length == 4);

        assert(ub320i_bridge_build_write_request(&request, 0x41, word, 0) ==
               -EINVAL);
        assert(ub320i_bridge_build_write_request(&request, 0x41, word, 4) ==
               -EINVAL);
        assert(ub320i_bridge_build_write_request(&request, 0x41, NULL, 1) ==
               -EINVAL);
}

static void test_bridge_transport_read_and_write(void)
{
        struct mock_bridge mock = { .response_status = 0x01,
                                    .channel_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u8 word[] = { 0x1f, 0xff };
        ub320i_transport_u8 value = 0;

        mock.registers[0x40] = 0x04;
        assert(ub320i_transport_bridge_read(&io, 0x40, &value, 1) == 0);
        assert(value == 0x04);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == 0x04);
        assert(mock.requests[0].value == 0x0040);
        assert(mock.requests[0].length == 2);

        assert(ub320i_transport_bridge_write(&io, 0x41, word, 2) == 0);
        assert(mock.request_count == 2);
        assert(mock.requests[1].request == 0x05);
        assert(mock.requests[1].value == 0x1f41);
        assert(mock.requests[1].index == 0x00ff);
        assert(mock.requests[1].length == 3);
        assert(mock.registers[0x41] == 0x1f);
        assert(mock.registers[0x42] == 0xff);
}

static void test_bridge_status_and_transport_errors(void)
{
        struct mock_bridge mock = { .response_status = 0x00,
                                    .channel_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 value = 0;
        const ub320i_transport_u8 byte = 0x07;

        assert(ub320i_transport_bridge_read(&io, 0x40, &value, 1) ==
               -EREMOTEIO);
        assert(ub320i_transport_bridge_write(&io, 0x40, &byte, 1) ==
               -EREMOTEIO);

        mock.fail_read = 1;
        assert(ub320i_transport_filter_set_run(&io, 1, NULL) ==
               -EREMOTEIO);
        assert(mock.request_count == 3);

        mock.fail_read = 0;
        mock.fail_write = 1;
        mock.response_status = 0x01;
        mock.registers[0x40] = 0x07;
        assert(ub320i_transport_filter_set_run(&io, 1, NULL) ==
               -EREMOTEIO);
}

static void test_filter_control_read_modify_write(void)
{
        struct mock_bridge mock = { .response_status = 0x01,
                                    .channel_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 updated = 0;

        mock.registers[0x40] = 0x04;
        assert(ub320i_transport_filter_set_ts_input(&io, 1, &updated) == 0);
        assert(updated == 0x07);
        assert(mock.registers[0x40] == 0x07);
        assert(mock.request_count == 2);
        assert(mock.requests[0].request == 0x04);
        assert(mock.requests[1].request == 0x05);
        assert(mock.requests[1].value == 0x0740);

        assert(ub320i_transport_filter_set_run(&io, 1, &updated) == 0);
        assert(updated == 0x0f);
        assert(mock.registers[0x40] == 0x0f);
        assert(mock.requests[2].request == 0x04);
        assert(mock.requests[3].request == 0x05);
        assert(mock.requests[3].value == 0x0f40);

        assert(ub320i_transport_filter_set_ts_input(&io, 0, &updated) == 0);
        assert(updated == 0x0c);
        assert(mock.registers[0x40] == 0x0c);

        /* No unnecessary write when the register already has the requested bit. */
        {
                unsigned int requests_before = mock.request_count;

                assert(ub320i_transport_filter_set_run(&io, 1, &updated) == 0);
                assert(updated == 0x0c);
                assert(mock.request_count == requests_before + 1);
        }
}

static void test_filter_update_rejects_unknown_bits(void)
{
        struct mock_bridge mock = { .response_status = 0x01,
                                    .channel_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);

        assert(ub320i_transport_filter_update_control(&io, 0x10, 0x10,
                                                       NULL) == -EINVAL);
        assert(ub320i_transport_filter_update_control(&io, 0x03, 0x04,
                                                       NULL) == -EINVAL);
        assert(mock.request_count == 0);
}

static void test_filter_reset_and_stream_channel_commands(void)
{
        struct mock_bridge mock = { .response_status = 0x01,
                                    .channel_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        struct ub320i_control_request request;

        assert(ub320i_bridge_build_filter_reset_request(&request, 0, 1) == 0);
        assert(request.request == 0x09);
        assert(request.value == 0x0100);
        assert(request.index == 0);
        assert(request.length == 1);

        assert(ub320i_transport_filter_reset(&io, 0, 1) == 0);
        assert(mock.requests[0].request == 0x09);
        assert(mock.requests[0].value == 0x0100);

        assert(ub320i_bridge_build_channel_request(
                &request, UB320I_BRIDGE_REQ_STREAM_START, 0) == 0);
        assert(request.request == 0x06);
        assert(request.value == 0);
        assert(request.index == 0);
        assert(request.length == 1);

        assert(ub320i_transport_channel_command(
                &io, UB320I_BRIDGE_REQ_STREAM_START, 0) == 0);
        assert(mock.requests[1].request == 0x06);
        assert(mock.requests[1].value == 0);
        assert(ub320i_transport_channel_command(
                &io, UB320I_BRIDGE_REQ_STREAM_STOP, 0) == 0);
        assert(mock.requests[2].request == 0x07);

        mock.channel_status = 0x00;
        assert(ub320i_transport_channel_command(
                &io, UB320I_BRIDGE_REQ_STREAM_START, 0) == -EREMOTEIO);
        assert(ub320i_bridge_build_channel_request(&request, 0x12, 0) ==
               -EINVAL);
}


static void test_opaque_query_shapes_and_raw_responses(void)
{
        struct mock_bridge mock = { .response_status = 0x01,
                                    .channel_status = 0x01,
                                    .opaque_response = 0x5a };
        struct ub320i_transport_io io = mock_io(&mock);
        struct ub320i_control_request request;
        ub320i_transport_u8 raw = 0;

        assert(ub320i_bridge_build_opaque_query_request(
                &request, UB320I_BRIDGE_REQ_OPAQUE_0A) == 0);
        assert(request.request == 0x0a);
        assert(request.value == 0);
        assert(request.index == 0);
        assert(request.length == 1);

        assert(ub320i_transport_opaque_query(
                &io, UB320I_BRIDGE_REQ_OPAQUE_0A, &raw) == 0);
        assert(raw == 0x5a);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == 0x0a);
        assert(mock.requests[0].value == 0);
        assert(mock.requests[0].index == 0);
        assert(mock.requests[0].length == 1);

        mock.opaque_response = 0xa5;
        raw = 0;
        assert(ub320i_transport_opaque_query(
                &io, UB320I_BRIDGE_REQ_OPAQUE_12, &raw) == 0);
        assert(raw == 0xa5);
        assert(mock.request_count == 2);
        assert(mock.requests[1].request == 0x12);
        assert(mock.requests[1].value == 0);
        assert(mock.requests[1].index == 0);
        assert(mock.requests[1].length == 1);

        assert(ub320i_bridge_build_opaque_query_request(&request, 0x0b) ==
               -EINVAL);
        assert(ub320i_transport_opaque_query(&io, 0x0b, &raw) == -EINVAL);
        assert(ub320i_transport_opaque_query(&io, 0x0a, NULL) == -EINVAL);
        assert(mock.request_count == 2);
}


/*
 * Record the KWorld filter-preparation success path without adding a
 * production coordinator: request 0x09, TS-input RMW on 0x40, captured
 * 0x1FFF writes to 0x41/0x43, then the raw 0x0A query.
 */
static void test_captured_filter_preparation_order(void)
{
        struct mock_bridge mock = {
                .response_status = 0x01,
                .channel_status = 0x01,
                .opaque_response = 0x6d,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 opaque = 0;

        mock.registers[0x40] = 0x04;

        assert(ub320i_transport_prepare_channel0_filter(&io, &opaque) == 0);
        assert(opaque == 0x6d);
        assert(mock.registers[0x40] == 0x07);
        assert(mock.registers[0x41] == 0x1f);
        assert(mock.registers[0x42] == 0xff);
        assert(mock.registers[0x43] == 0x1f);
        assert(mock.registers[0x44] == 0xff);

        assert(mock.request_count == 6);

        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_FILTER_RESET);
        assert(mock.requests[0].value == 0x0100);
        assert(mock.requests[0].index == 0);
        assert(mock.requests[0].length == 1);

        assert(mock.requests[1].request == UB320I_BRIDGE_REQ_READ);
        assert(mock.requests[1].value == 0x0040);
        assert(mock.requests[1].length == 2);

        assert(mock.requests[2].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[2].value == 0x0740);
        assert(mock.requests[2].index == 0);
        assert(mock.requests[2].length == 2);

        assert(mock.requests[3].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[3].value == 0x1f41);
        assert(mock.requests[3].index == 0x00ff);
        assert(mock.requests[3].length == 3);

        assert(mock.requests[4].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[4].value == 0x1f43);
        assert(mock.requests[4].index == 0x00ff);
        assert(mock.requests[4].length == 3);

        assert(mock.requests[5].request == UB320I_BRIDGE_REQ_OPAQUE_0A);
        assert(mock.requests[5].value == 0);
        assert(mock.requests[5].index == 0);
        assert(mock.requests[5].length == 1);
}


static void test_channel_index_bridge_write_encoding(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u8 data[] = { 0x55, 0xaa };

        assert(ub320i_transport_bridge_write_channel(
                &io, 1, 0x02, data, sizeof(data)) == 0);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[0].value == 0x5582);
        assert(mock.requests[0].index == 0x00aa);
        assert(mock.requests[0].length == 3);

        assert(ub320i_transport_bridge_write_channel(
                &io, 2, 0x02, data, sizeof(data)) == -EINVAL);
        assert(ub320i_transport_bridge_write_channel(
                &io, 0, 0x80, data, sizeof(data)) == -EINVAL);
        assert(mock.request_count == 1);
}



static void test_read_pid_filter_table_snapshot(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 snapshot[UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE];
        unsigned int i;

        for (i = 0; i < UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE; i++)
                mock.registers[i] = (ub320i_transport_u8)(i * 3u + 5u);
        memset(snapshot, 0, sizeof(snapshot));

        assert(ub320i_transport_read_pid_filter_snapshot(
                &io, 0, snapshot) == 0);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_READ);
        assert(mock.requests[0].value == 0x0000);
        assert(mock.requests[0].index == 0);
        assert(mock.requests[0].length ==
               UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE + 1u);
        for (i = 0; i < UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE; i++)
                assert(snapshot[i] == mock.registers[i]);
}

static void test_bridge_read_block_channel_encoding_and_failures(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 value = 0x5a;
        ub320i_transport_u8 snapshot[UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE];

        assert(ub320i_transport_bridge_read_block(
                &io, 1, 0x10, &value, 1) == 0);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_READ);
        assert(mock.requests[0].value == 0x0090);
        assert(mock.requests[0].length == 2);

        memset(&mock, 0, sizeof(mock));
        mock.response_status = 0x01;
        mock.fail_read = 1;
        io = mock_io(&mock);
        memset(snapshot, 0xa5, sizeof(snapshot));
        assert(ub320i_transport_read_pid_filter_snapshot(
                &io, 0, snapshot) == -EREMOTEIO);
        assert(mock.request_count == 1);
        for (unsigned int i = 0; i < sizeof(snapshot); i++)
                assert(snapshot[i] == 0xa5);

        memset(&mock, 0, sizeof(mock));
        io = mock_io(&mock);
        assert(ub320i_transport_bridge_read_block(
                &io, 0, 0x7f, snapshot, 2) == -EINVAL);
        assert(ub320i_transport_bridge_read_block(
                &io, 2, 0, snapshot, 1) == -EINVAL);
        assert(ub320i_transport_bridge_read_block(
                &io, 0, 0, snapshot, 0) == -EINVAL);
        assert(ub320i_transport_bridge_read_block(
                &io, 0, 0, snapshot,
                UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE + 1u) == -EINVAL);
        assert(mock.request_count == 0);
}

static void test_bridge_block_chunking_and_zero_skip(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u8 data[] = {
                0x11, 0x22, 0x33, 0x00, 0x00, 0x00, 0x77
        };

        assert(ub320i_transport_bridge_write_block(
                &io, 0, 0x10, data, sizeof(data), 1) == 0);
        assert(mock.request_count == 2);

        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[0].value == 0x1110);
        assert(mock.requests[0].index == 0x3322);
        assert(mock.requests[0].length == 4);

        /* The all-zero middle chunk is skipped, but register offset advances. */
        assert(mock.requests[1].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[1].value == 0x7716);
        assert(mock.requests[1].index == 0);
        assert(mock.requests[1].length == 2);

        assert(mock.registers[0x10] == 0x11);
        assert(mock.registers[0x11] == 0x22);
        assert(mock.registers[0x12] == 0x33);
        assert(mock.registers[0x13] == 0);
        assert(mock.registers[0x14] == 0);
        assert(mock.registers[0x15] == 0);
        assert(mock.registers[0x16] == 0x77);
}

static void test_bridge_block_without_zero_skip(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u8 data[] = {
                0x11, 0x22, 0x33, 0x00, 0x00, 0x00, 0x77
        };

        assert(ub320i_transport_bridge_write_block(
                &io, 0, 0x10, data, sizeof(data), 0) == 0);
        assert(mock.request_count == 3);
        assert(mock.requests[0].value == 0x1110);
        assert(mock.requests[0].index == 0x3322);
        assert(mock.requests[0].length == 4);
        assert(mock.requests[1].value == 0x0013);
        assert(mock.requests[1].index == 0);
        assert(mock.requests[1].length == 4);
        assert(mock.requests[2].value == 0x7716);
        assert(mock.requests[2].index == 0);
        assert(mock.requests[2].length == 2);
}

static void test_bridge_block_failure_aborts_and_validates_range(void)
{
        struct mock_bridge mock = {
                .response_status = 0x01,
                .fail_write = 1,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u8 data[] = { 0x01, 0x02, 0x03, 0x04 };

        assert(ub320i_transport_bridge_write_block(
                &io, 0, 0x20, data, sizeof(data), 0) == -EREMOTEIO);
        assert(mock.request_count == 1);

        memset(&mock, 0, sizeof(mock));
        io = mock_io(&mock);
        assert(ub320i_transport_bridge_write_block(
                &io, 0, 0x7f, data, 2, 0) == -EINVAL);
        assert(ub320i_transport_bridge_write_block(
                &io, 2, 0, data, 1, 0) == -EINVAL);
        assert(ub320i_transport_bridge_write_block(
                &io, 0, 0, NULL, 1, 0) == -EINVAL);
        assert(mock.request_count == 0);
}

static void test_program_pid_filter_table(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u16 pids[] = { 0x1234, 0x1abc, 0x0000 };
        unsigned int i;

        assert(ub320i_transport_program_pid_filter_table(
                &io, 0, pids, 2) == 0);
        assert(mock.request_count == UB320I_PID_FILTER_ENTRY_COUNT);

        for (i = 0; i < UB320I_PID_FILTER_ENTRY_COUNT; i++) {
                ub320i_transport_u16 pid = i < 2 ? pids[i] : 0;
                const struct ub320i_control_request *request =
                        &mock.requests[i];

                assert(request->request == UB320I_BRIDGE_REQ_WRITE);
                assert(request->value ==
                       (((ub320i_transport_u16)(pid >> 8) << 8) |
                        (ub320i_transport_u16)(i * 2u)));
                assert(request->index == (pid & 0xffu));
                assert(request->length == 3);
                assert(mock.registers[i * 2u] == (pid >> 8));
                assert(mock.registers[i * 2u + 1u] == (pid & 0xffu));
        }

        /* Empty table is represented by 32 zero writes, not skipped writes. */
        memset(&mock, 0, sizeof(mock));
        mock.response_status = 0x01;
        io = mock_io(&mock);
        assert(ub320i_transport_program_pid_filter_table(
                &io, 0, pids, 0) == 0);
        assert(mock.request_count == UB320I_PID_FILTER_ENTRY_COUNT);
        for (i = 0; i < UB320I_PID_FILTER_ENTRY_COUNT; i++) {
                assert(mock.requests[i].value == i * 2u);
                assert(mock.requests[i].index == 0);
        }
}

static void test_pid_filter_table_validation_and_failure(void)
{
        struct mock_bridge mock = { .response_status = 0x01 };
        struct ub320i_transport_io io = mock_io(&mock);
        const ub320i_transport_u16 pids[] = { 0x0123 };

        assert(ub320i_transport_program_pid_filter_table(
                &io, 0, NULL, 1) == -EINVAL);
        assert(ub320i_transport_program_pid_filter_table(
                &io, 0, pids, UB320I_PID_FILTER_ENTRY_COUNT + 1u) ==
               -EINVAL);
        assert(ub320i_transport_program_pid_filter_table(
                &io, 2, pids, 1) == -EINVAL);
        assert(mock.request_count == 0);

        mock.fail_write = 1;
        assert(ub320i_transport_program_pid_filter_table(
                &io, 0, pids, 1) == -EREMOTEIO);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[0].value == 0x0100);
        assert(mock.requests[0].index == 0x0023);
}

static void test_filter_preparation_stops_on_first_error(void)
{
        struct mock_bridge mock = {
                .response_status = 0x01,
                .channel_status = 0x00,
                .opaque_response = 0x6d,
        };
        struct ub320i_transport_io io = mock_io(&mock);
        ub320i_transport_u8 opaque = 0xa5;

        /* A failed filter-reset response prevents all later operations. */
        assert(ub320i_transport_prepare_channel0_filter(&io, &opaque) ==
               -EREMOTEIO);
        assert(mock.request_count == 1);
        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_FILTER_RESET);
        assert(opaque == 0xa5);

        /* A failed 0x40 read prevents its write and filter-word programming. */
        memset(&mock, 0, sizeof(mock));
        mock.response_status = 0x01;
        mock.channel_status = 0x01;
        mock.fail_read = 1;
        io = mock_io(&mock);
        assert(ub320i_transport_prepare_channel0_filter(&io, &opaque) ==
               -EREMOTEIO);
        assert(mock.request_count == 2);
        assert(mock.requests[0].request == UB320I_BRIDGE_REQ_FILTER_RESET);
        assert(mock.requests[1].request == UB320I_BRIDGE_REQ_READ);

        /* A failed 0x40 write prevents both filter-word writes and 0x0A. */
        memset(&mock, 0, sizeof(mock));
        mock.response_status = 0x01;
        mock.channel_status = 0x01;
        mock.registers[0x40] = 0x04;
        mock.fail_write = 1;
        io = mock_io(&mock);
        assert(ub320i_transport_prepare_channel0_filter(&io, &opaque) ==
               -EREMOTEIO);
        assert(mock.request_count == 3);
        assert(mock.requests[2].request == UB320I_BRIDGE_REQ_WRITE);
        assert(mock.requests[2].value == 0x0740);

        /* The opaque query is last; a transport error leaves its output intact. */
        memset(&mock, 0, sizeof(mock));
        mock.response_status = 0x01;
        mock.channel_status = 0x01;
        mock.fail_opaque = 1;
        io = mock_io(&mock);
        opaque = 0xa5;
        assert(ub320i_transport_prepare_channel0_filter(&io, &opaque) ==
               -EIO);
        assert(mock.request_count == 6);
        assert(mock.requests[5].request == UB320I_BRIDGE_REQ_OPAQUE_0A);
        assert(opaque == 0xa5);
}

int main(void)
{
        test_bridge_read_builder();
        test_bridge_write_builder_packing();
        test_bridge_transport_read_and_write();
        test_bridge_status_and_transport_errors();
        test_filter_control_read_modify_write();
        test_filter_update_rejects_unknown_bits();
        test_filter_reset_and_stream_channel_commands();
        test_opaque_query_shapes_and_raw_responses();
        test_captured_filter_preparation_order();
        test_filter_preparation_stops_on_first_error();
        test_channel_index_bridge_write_encoding();
        test_read_pid_filter_table_snapshot();
        test_bridge_read_block_channel_encoding_and_failures();
        test_bridge_block_chunking_and_zero_skip();
        test_bridge_block_without_zero_skip();
        test_bridge_block_failure_aborts_and_validates_range();
        test_program_pid_filter_table();
        test_pid_filter_table_validation_and_failure();

        puts("UB320-i bridge/stream control tests: PASS");
        return 0;
}
