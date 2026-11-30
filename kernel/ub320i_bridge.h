/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_BRIDGE_H
#define UB320I_BRIDGE_H

/*
 * Host-testable bridge/filter/stream control helpers.
 *
 * The field encodings are reconstructed from the KWorld x64 driver and the
 * supplied USBPcap capture. These helpers deliberately have no probe-time
 * caller: they are not permission to activate the bridge or stream path.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stdint.h>
#include <string.h>
#endif

#include "ub320i_transport.h"

#define UB320I_BRIDGE_REQ_READ          0x04u
#define UB320I_BRIDGE_REQ_WRITE         0x05u
#define UB320I_BRIDGE_REQ_STREAM_START  0x06u
#define UB320I_BRIDGE_REQ_STREAM_STOP   0x07u
#define UB320I_BRIDGE_REQ_FILTER_RESET  0x09u
#define UB320I_BRIDGE_REQ_OPAQUE_0A     0x0au
#define UB320I_BRIDGE_REQ_OPAQUE_12     0x12u

#define UB320I_BRIDGE_MAX_DATA_BYTES    3u
#define UB320I_FILTER_CONTROL_REGISTER  0x40u
#define UB320I_FILTER_CONTROL_INPUT_MASK 0x03u
#define UB320I_FILTER_CONTROL_RESET_BIT 0x04u
#define UB320I_FILTER_CONTROL_RUN_BIT   0x08u
#define UB320I_FILTER_CONTROL_UPDATE_MASK 0x0bu

/*
 * Request 0x04 reads bridge registers. The returned control-IN buffer starts
 * with status 0x01, followed by data. The observed register-0x40 operation
 * reads one byte; this bounded helper also permits up to three data bytes.
 */
static inline int
ub320i_bridge_build_read_request(struct ub320i_control_request *request,
                                 ub320i_transport_u8 reg,
                                 ub320i_transport_u8 data_length)
{
        if (!request || data_length == 0 ||
            data_length > UB320I_BRIDGE_MAX_DATA_BYTES)
                return -EINVAL;

        ub320i_build_request(request, UB320I_BRIDGE_REQ_READ, reg, 0,
                             (ub320i_transport_u16)data_length + 1u);
        return 0;
}

/*
 * Request 0x05 writes one to three bytes. The first data byte occupies the
 * high byte of wValue; subsequent bytes occupy wIndex low byte first.
 * For example, 0x41 <- 1F FF serializes as wValue=0x1F41,wIndex=0x00FF.
 */
static inline int
ub320i_bridge_build_write_request(struct ub320i_control_request *request,
                                  ub320i_transport_u8 reg,
                                  const ub320i_transport_u8 *data,
                                  ub320i_transport_u8 data_length)
{
        ub320i_transport_u16 value;
        ub320i_transport_u16 index = 0;

        if (!request || !data || data_length == 0 ||
            data_length > UB320I_BRIDGE_MAX_DATA_BYTES)
                return -EINVAL;

        value = (ub320i_transport_u16)reg |
                ((ub320i_transport_u16)data[0] << 8);
        if (data_length > 1)
                index = data[1];
        if (data_length > 2)
                index |= (ub320i_transport_u16)data[2] << 8;

        ub320i_build_request(request, UB320I_BRIDGE_REQ_WRITE, value, index,
                             (ub320i_transport_u16)data_length + 1u);
        return 0;
}

static inline int
ub320i_bridge_build_channel_request(struct ub320i_control_request *request,
                                    ub320i_transport_u8 request_id,
                                    ub320i_transport_u8 channel)
{
        if (!request ||
            (request_id != UB320I_BRIDGE_REQ_STREAM_START &&
             request_id != UB320I_BRIDGE_REQ_STREAM_STOP))
                return -EINVAL;

        ub320i_build_request(request, request_id, channel, 0, 1);
        return 0;
}

static inline int
ub320i_bridge_build_filter_reset_request(
                struct ub320i_control_request *request,
                ub320i_transport_u8 channel,
                ub320i_transport_u8 mode)
{
        if (!request)
                return -EINVAL;

        ub320i_build_request(request, UB320I_BRIDGE_REQ_FILTER_RESET,
                             ((ub320i_transport_u16)mode << 8) | channel,
                             0, 1);
        return 0;
}

/* Execute a status-prefixed 0x04 read and copy only the returned register data. */
static inline int
ub320i_transport_bridge_read(const struct ub320i_transport_io *io,
                             ub320i_transport_u8 reg,
                             ub320i_transport_u8 *data,
                             ub320i_transport_u8 data_length)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[UB320I_BRIDGE_MAX_DATA_BYTES + 1u];
        int ret;

        if (!io || !io->control_in || !data)
                return -EINVAL;
        ret = ub320i_bridge_build_read_request(&request, reg, data_length);
        if (ret)
                return ret;

        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length ||
            response[0] != UB320I_I2C_STATUS_OK)
                return -EREMOTEIO;

        memcpy(data, response + 1, data_length);
        return 0;
}

/* Execute a status-prefixed 0x05 register write; no retries are invented here. */
static inline int
ub320i_transport_bridge_write_channel(
                              const struct ub320i_transport_io *io,
                              ub320i_transport_u8 channel,
                              ub320i_transport_u8 reg,
                              const ub320i_transport_u8 *data,
                              ub320i_transport_u8 data_length)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[UB320I_BRIDGE_MAX_DATA_BYTES + 1u];
        int ret;

        if (!io || !io->control_in || channel > 1u || reg > 0x7fu)
                return -EINVAL;
        if (channel)
                reg |= 0x80u;

        ret = ub320i_bridge_build_write_request(&request, reg, data,
                                                data_length);
        if (ret)
                return ret;

        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length ||
            response[0] != UB320I_I2C_STATUS_OK)
                return -EREMOTEIO;

        return 0;
}

/* Device-index-zero convenience form used by the captured UB320-i path. */
static inline int
ub320i_transport_bridge_write(const struct ub320i_transport_io *io,
                              ub320i_transport_u8 reg,
                              const ub320i_transport_u8 *data,
                              ub320i_transport_u8 data_length)
{
        return ub320i_transport_bridge_write_channel(
                io, 0, reg, data, data_length);
}

/*
 * Execute a one-byte channel command. The capture records 0x01 for the
 * observed start/stop operations; this helper validates only that captured
 * success response and intentionally does not retry.
 */
static inline int
ub320i_transport_channel_command(const struct ub320i_transport_io *io,
                                 ub320i_transport_u8 request_id,
                                 ub320i_transport_u8 channel)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[1];
        int ret;

        if (!io || !io->control_in)
                return -EINVAL;
        ret = ub320i_bridge_build_channel_request(&request, request_id,
                                                  channel);
        if (ret)
                return ret;

        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length || response[0] != UB320I_I2C_STATUS_OK)
                return -EREMOTEIO;
        return 0;
}

/*
 * The Windows single-PID reconfiguration path snapshots registers 0x00..0x40
 * in one request-0x04 transfer. Keep this bound explicit: 65 data bytes plus
 * the leading status byte fit in the fixed response buffer below.
 */
#define UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE 0x41u

/*
 * Read a bounded contiguous bridge-register block through request 0x04.
 * The response is status-prefixed; only the following data bytes are copied.
 * Channel one uses the alternate bit-7 register-selector encoding.
 */
static inline int
ub320i_transport_bridge_read_block(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 channel,
                ub320i_transport_u8 start_reg,
                ub320i_transport_u8 *data,
                ub320i_transport_u16 data_length)
{
        ub320i_transport_u8 response[
                UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE + 1u];
        struct ub320i_control_request request;
        ub320i_transport_u8 reg;
        int ret;

        if (!io || !io->control_in || !data || channel > 1u ||
            !data_length ||
            data_length > UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE ||
            start_reg > 0x7fu ||
            (unsigned int)start_reg + (unsigned int)data_length > 0x80u)
                return -EINVAL;

        reg = channel ? (ub320i_transport_u8)(start_reg | 0x80u) :
                        start_reg;
        ub320i_build_request(&request, UB320I_BRIDGE_REQ_READ, reg, 0,
                             data_length + 1u);

        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length ||
            response[0] != UB320I_I2C_STATUS_OK)
                return -EREMOTEIO;

        memcpy(data, response + 1, data_length);
        return 0;
}

/* Capture the exact 65-byte PID/control table image used by the Windows path. */
static inline int
ub320i_transport_read_pid_filter_snapshot(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 channel,
                ub320i_transport_u8 snapshot[
                        UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE])
{
        return ub320i_transport_bridge_read_block(
                io, channel, 0, snapshot,
                UB320I_BRIDGE_TABLE_SNAPSHOT_SIZE);
}

/*
 * Reproduce the vendor's generic multi-register writer (VA 0x15BD8).
 *
 * Writes a byte range in sequential request-0x05 chunks of at most three
 * bytes. The register selector advances by the actual chunk size. When
 * skip_zero_chunks is nonzero, an individual all-zero chunk is omitted while
 * the source offset and register address still advance. A failure aborts the
 * remaining range; no retry is added.
 */
static inline int
ub320i_transport_bridge_write_block(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 channel,
                ub320i_transport_u8 start_reg,
                const ub320i_transport_u8 *data,
                ub320i_transport_u16 length,
                int skip_zero_chunks)
{
        ub320i_transport_u16 offset = 0;

        if (!io || !io->control_in || channel > 1u || start_reg > 0x7fu ||
            (length && !data) ||
            (unsigned int)start_reg + (unsigned int)length > 0x80u)
                return -EINVAL;

        while (offset < length) {
                ub320i_transport_u16 remaining = length - offset;
                ub320i_transport_u8 chunk_length =
                        remaining > UB320I_BRIDGE_MAX_DATA_BYTES ?
                        UB320I_BRIDGE_MAX_DATA_BYTES :
                        (ub320i_transport_u8)remaining;
                ub320i_transport_u8 reg =
                        (ub320i_transport_u8)(start_reg + offset);
                int all_zero = skip_zero_chunks;
                unsigned int i;
                int ret;

                for (i = 0; i < chunk_length && all_zero; i++) {
                        if (data[offset + i] != 0)
                                all_zero = 0;
                }

                if (!all_zero) {
                        ret = ub320i_transport_bridge_write_channel(
                                io, channel, reg, data + offset,
                                chunk_length);
                        if (ret)
                                return ret;
                }

                offset += chunk_length;
        }

        return 0;
}

/*
 * Program the captured 32-entry PID table (register pairs 0x00..0x3F).
 *
 * The Windows BDA path accepts up to 32 16-bit PIDs, zero-fills unused slots,
 * then writes every slot in order. Each PID is sent high byte first in one
 * request-0x05 transaction at register 2*i. Channel index one sets bit 7 of
 * the register selector; channel zero is the UB320-i capture path.
 *
 * This helper does not mask PID bits, infer wildcard values, or retry failed
 * writes. It aborts at the first failed transaction. The caller owns the PID
 * array for the duration of the synchronous operation. The helper has no
 * probe/startup/stream production caller.
 */
#define UB320I_PID_FILTER_ENTRY_COUNT 32u

static inline int
ub320i_transport_program_pid_filter_table(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 channel,
                const ub320i_transport_u16 *pids,
                ub320i_transport_u8 pid_count)
{
        ub320i_transport_u8 data[2];
        unsigned int i;

        if (!io || !io->control_in || !pids || channel > 1u ||
            pid_count > UB320I_PID_FILTER_ENTRY_COUNT)
                return -EINVAL;

        for (i = 0; i < UB320I_PID_FILTER_ENTRY_COUNT; i++) {
                ub320i_transport_u16 pid =
                        i < pid_count ? pids[i] : 0;
                int ret;

                data[0] = (ub320i_transport_u8)(pid >> 8);
                data[1] = (ub320i_transport_u8)pid;
                ret = ub320i_transport_bridge_write_channel(
                        io, channel, (ub320i_transport_u8)(i * 2u),
                        data, sizeof(data));
                if (ret)
                        return ret;
        }

        return 0;
}

/*
 * Requests 0x0A and 0x12 are intentionally unnamed. Static call-site and
 * capture analysis establishes only a zeroed setup packet and one-byte
 * response. Keep their returned bytes opaque; do not infer lock/readiness,
 * reset, power or other semantics.
 */
static inline int
ub320i_bridge_build_opaque_query_request(
                struct ub320i_control_request *request,
                ub320i_transport_u8 request_id)
{
        if (!request ||
            (request_id != UB320I_BRIDGE_REQ_OPAQUE_0A &&
             request_id != UB320I_BRIDGE_REQ_OPAQUE_12))
                return -EINVAL;

        ub320i_build_request(request, request_id, 0, 0, 1);
        return 0;
}

/*
 * Perform one captured opaque one-byte query and return its raw byte without
 * interpretation. The 0x12 caller must independently enforce the recovered
 * type-0x11/object-state condition; this helper does not guess that state.
 */
static inline int
ub320i_transport_opaque_query(const struct ub320i_transport_io *io,
                              ub320i_transport_u8 request_id,
                              ub320i_transport_u8 *raw_response)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[1];
        int ret;

        if (!io || !io->control_in || !raw_response)
                return -EINVAL;

        ret = ub320i_bridge_build_opaque_query_request(&request,
                                                       request_id);
        if (ret)
                return ret;

        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length)
                return -EREMOTEIO;

        *raw_response = response[0];
        return 0;
}

/* Request 0x09: channel in low wValue byte, mode in high byte. */
static inline int
ub320i_transport_filter_reset(const struct ub320i_transport_io *io,
                              ub320i_transport_u8 channel,
                              ub320i_transport_u8 mode)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[1];
        int ret;

        if (!io || !io->control_in)
                return -EINVAL;
        ret = ub320i_bridge_build_filter_reset_request(&request, channel,
                                                       mode);
        if (ret)
                return ret;

        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length || response[0] != UB320I_I2C_STATUS_OK)
                return -EREMOTEIO;
        return 0;
}

/*
 * Update only the independently corroborated bits in filter control register
 * 0x40. Bits 0-1 control TS input; bit 3 is the run bit. Other bits are
 * preserved. No stream command is sent and no setup ordering is assumed here.
 */
static inline int
ub320i_transport_filter_update_control(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 mask,
                ub320i_transport_u8 value,
                ub320i_transport_u8 *updated_value)
{
        ub320i_transport_u8 current_value;
        ub320i_transport_u8 next;
        int ret;

        if (!io || !io->control_in ||
            (mask & (ub320i_transport_u8)~UB320I_FILTER_CONTROL_UPDATE_MASK) ||
            (value & (ub320i_transport_u8)~mask))
                return -EINVAL;

        ret = ub320i_transport_bridge_read(io,
                                           UB320I_FILTER_CONTROL_REGISTER,
                                           &current_value, 1);
        if (ret)
                return ret;

        next = (current_value & (ub320i_transport_u8)~mask) | value;
        if (next != current_value) {
                ret = ub320i_transport_bridge_write(
                        io, UB320I_FILTER_CONTROL_REGISTER, &next, 1);
                if (ret)
                        return ret;
        }

        if (updated_value)
                *updated_value = next;
        return 0;
}

static inline int
ub320i_transport_filter_set_ts_input(
                const struct ub320i_transport_io *io,
                int enabled,
                ub320i_transport_u8 *updated_value)
{
        return ub320i_transport_filter_update_control(
                io, UB320I_FILTER_CONTROL_INPUT_MASK,
                enabled ? UB320I_FILTER_CONTROL_INPUT_MASK : 0,
                updated_value);
}

static inline int
ub320i_transport_filter_set_run(
                const struct ub320i_transport_io *io,
                int enabled,
                ub320i_transport_u8 *updated_value)
{
        return ub320i_transport_filter_update_control(
                io, UB320I_FILTER_CONTROL_RUN_BIT,
                enabled ? UB320I_FILTER_CONTROL_RUN_BIT : 0,
                updated_value);
}

/*
 * Prepare the captured channel-zero filter state before the host reader starts.
 *
 * KWorld's type-0x11 success path performs, in this order:
 *   1. request 0x09, channel 0, mode 1;
 *   2. register 0x40 read/modify/write to enable TS-input bits 0-1;
 *   3. write 0x1FFF to filter words 0x41 and 0x43;
 *   4. issue the opaque 0x0A query and return its raw byte to the caller.
 *
 * The 0x0A byte is deliberately not interpreted as lock/readiness/success.
 * The 0x1FFF values are copied from the UB320-i capture; their board-specific
 * functional purpose is not inferred. The helper has no production caller.
 */
static inline int
ub320i_transport_prepare_channel0_filter(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 *opaque_state)
{
        static const ub320i_transport_u8 filter_word[] = { 0x1f, 0xff };
        ub320i_transport_u8 control_value;
        int ret;

        if (!io || !io->control_in || !opaque_state)
                return -EINVAL;

        ret = ub320i_transport_filter_reset(io, 0, 1);
        if (ret)
                return ret;

        ret = ub320i_transport_filter_set_ts_input(io, 1, &control_value);
        if (ret)
                return ret;
        if ((control_value & UB320I_FILTER_CONTROL_INPUT_MASK) !=
            UB320I_FILTER_CONTROL_INPUT_MASK)
                return -EREMOTEIO;

        ret = ub320i_transport_bridge_write(io, 0x41, filter_word,
                                            sizeof(filter_word));
        if (ret)
                return ret;

        ret = ub320i_transport_bridge_write(io, 0x43, filter_word,
                                            sizeof(filter_word));
        if (ret)
                return ret;

        return ub320i_transport_opaque_query(
                io, UB320I_BRIDGE_REQ_OPAQUE_0A, opaque_state);
}

#endif /* UB320I_BRIDGE_H */
