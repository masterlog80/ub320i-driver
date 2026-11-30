/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_TRANSPORT_H
#define UB320I_TRANSPORT_H

/*
 * Testable operations layered over the pure USB setup builders.
 *
 * The I/O boundary is injected so host tests can exercise request order,
 * response handling and retry policy without a USB device. The kernel adapter
 * must use a DMA-safe bounce buffer inside control_in().
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_transport_u8;
typedef u16 ub320i_transport_u16;
#else
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_transport_u8;
typedef uint16_t ub320i_transport_u16;
#endif

#include "ub320i_protocol.h"

struct ub320i_transport_io {
	void *context;
	int (*control_in)(void *context,
			  const struct ub320i_control_request *request,
			  ub320i_transport_u8 *response,
			  ub320i_transport_u16 response_capacity);
	void (*delay_ms)(void *context, unsigned int milliseconds);
};

/*
 * Read the 58-byte device configuration block with the captured, read-only
 * vendor-IN request 0x0C. This helper performs one request only: it does not
 * retry and copies the response to caller memory only after a full transfer.
 */
static inline int
ub320i_transport_read_device_config(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 config[UB320I_DEVICE_CONFIG_SIZE])
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[UB320I_DEVICE_CONFIG_SIZE];
        int ret;

        if (!io || !io->control_in || !config)
                return -EINVAL;

        ub320i_build_device_config_read_request(&request);
        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != UB320I_DEVICE_CONFIG_SIZE)
                return -EREMOTEIO;

        memcpy(config, response, sizeof(response));
        return 0;
}

/*
 * Read the captured request-0x09 transform-state byte. Windows retries up to
 * ten times until the response is exactly 1, waiting 10 ms between attempts.
 * Its caller then sets the host-transform bypass marker when the final byte
 * is nonzero. Preserve that distinction: this is not the 0x09/value=1,
 * zero-length filter-reset command.
 *
 * bypass is written only after a complete one-byte response sequence.
 */
static inline int
ub320i_transport_read_host_transform_bypass(
                const struct ub320i_transport_io *io,
                ub320i_transport_u8 *bypass)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response = 0;
        unsigned int attempt;
        int ret;

        if (!io || !io->control_in || !bypass)
                return -EINVAL;

        ub320i_build_transform_state_read_request(&request);
        for (attempt = 0; attempt < UB320I_RETRY_MAX_ATTEMPTS; attempt++) {
                ret = io->control_in(io->context, &request, &response,
                                     sizeof(response));
                if (ret < 0)
                        return ret;
                if (ret != UB320I_TRANSFORM_STATE_LENGTH)
                        return -EREMOTEIO;

                if (response == 0x01u)
                        break;

                if (attempt + 1u < UB320I_RETRY_MAX_ATTEMPTS &&
                    io->delay_ms)
                        io->delay_ms(io->context, UB320I_RETRY_DELAY_MS);
        }

        *bypass = (ub320i_transport_u8)(response != 0);
        return 0;
}

/*
 * Execute one bRequest=0x08 GPIO masked update.
 * Success returns 0 and stores the raw one-byte reply in readback.
 * The reply is deliberately not interpreted as a status byte.
 */
static inline int
ub320i_transport_gpio_update(const struct ub320i_transport_io *io,
			     ub320i_transport_u8 value,
			     ub320i_transport_u8 mask,
			     ub320i_transport_u8 *readback)
{
	struct ub320i_control_request request;
	ub320i_transport_u8 response[1];
	int ret;

	if (!io || !io->control_in || !readback)
		return -EINVAL;

	ub320i_build_gpio_request(&request, value, mask);
	ret = io->control_in(io->context, &request, response,
			     sizeof(response));
	if (ret < 0)
		return ret;
	if (ret != request.length)
		return -EREMOTEIO;

	*readback = response[0];
	return 0;
}

/*
 * Execute one status-prefixed 0x02 I2C-shaped read attempt. The caller owns
 * retry policy; this is used by startup's outer capability-probe loop.
 */
static inline int
ub320i_transport_i2c_read(const struct ub320i_transport_io *io,
                          ub320i_transport_u8 address_byte,
                          ub320i_transport_u8 reg,
                          ub320i_transport_u16 index,
                          ub320i_transport_u8 *data,
                          ub320i_transport_u8 data_length)
{
        struct ub320i_control_request request;
        ub320i_transport_u8 response[UB320I_I2C_MAX_READ_BYTES + 1u];
        int ret;

        if (!io || !io->control_in || !data || data_length == 0 ||
            data_length > UB320I_I2C_MAX_READ_BYTES)
                return -EINVAL;

        ub320i_build_i2c_read_request(&request, address_byte, reg, index,
                                      data_length);
        ret = io->control_in(io->context, &request, response,
                             sizeof(response));
        if (ret < 0)
                return ret;
        if (ret != request.length ||
            !ub320i_i2c_read_response_ok(response, request.length,
                                         data_length))
                return -EREMOTEIO;

        memcpy(data, response + 1, data_length);
        return 0;
}

/*
 * Retry one individual I2C read up to 10 attempts with 10 ms gaps. This
 * matches the Windows helper used by callback predicate VA 0x1AEDC. Startup's
 * capability probe deliberately uses the one-shot helper above inside its
 * own retry loop, avoiding a nested 100-attempt retry.
 */
static inline int
ub320i_transport_i2c_read_retry(const struct ub320i_transport_io *io,
                                ub320i_transport_u8 address_byte,
                                ub320i_transport_u8 reg,
                                ub320i_transport_u16 index,
                                ub320i_transport_u8 *data,
                                ub320i_transport_u8 data_length)
{
        unsigned int attempt;
        int ret = -EREMOTEIO;

        if (!io || !io->control_in || !data || data_length == 0 ||
            data_length > UB320I_I2C_MAX_READ_BYTES)
                return -EINVAL;

        for (attempt = 0; attempt < UB320I_RETRY_MAX_ATTEMPTS; attempt++) {
                ret = ub320i_transport_i2c_read(io, address_byte, reg,
                                                index, data, data_length);
                if (!ret)
                        return 0;

                if (attempt + 1u < UB320I_RETRY_MAX_ATTEMPTS &&
                    io->delay_ms)
                        io->delay_ms(io->context, UB320I_RETRY_DELAY_MS);
        }

        return ret;
}

/*
 * Execute one status-prefixed 0x03 or 0x14 request, retrying the individual
 * operation at most 10 times with 10 ms gaps. Only a complete response whose
 * leading status byte equals 0x01 is considered success.
 *
 * This does not retry an enclosing multi-register group.
 */
static inline int
ub320i_transport_i2c_write(const struct ub320i_transport_io *io,
			   ub320i_transport_u8 request_id,
			   ub320i_transport_u8 address_byte,
			   ub320i_transport_u8 reg,
			   const ub320i_transport_u8 *data,
			   ub320i_transport_u8 data_length)
{
	struct ub320i_control_request request;
	ub320i_transport_u8 response[UB320I_I2C_MAX_WRITE_BYTES + 1u];
	unsigned int attempt;
	int ret = -EREMOTEIO;

	if (!io || !io->control_in)
		return -EINVAL;

	ret = ub320i_build_i2c_write_request(&request, request_id,
					    address_byte, reg, data,
					    data_length);
	if (ret)
		return -EINVAL;

	for (attempt = 0; attempt < UB320I_RETRY_MAX_ATTEMPTS; attempt++) {
		ret = io->control_in(io->context, &request, response,
				     sizeof(response));
		if (ret == request.length &&
		    ub320i_i2c_write_response_ok(response, ret, data_length))
			return 0;

		if (ret >= 0)
			ret = -EREMOTEIO;

		if (attempt + 1u < UB320I_RETRY_MAX_ATTEMPTS &&
		    io->delay_ms)
			io->delay_ms(io->context, UB320I_RETRY_DELAY_MS);
	}

	return ret;
}

/*
 * Write one register behind the captured 0xEE:0x02 gate-like sequence:
 *   0x14: EE:02 = 1 (write without STOP)
 *   0x03: target address/register/data
 *   0x03: EE:02 = 0 (close)
 *
 * Once gate-open succeeds, close is attempted even if the target write fails.
 * A target-write error takes precedence; otherwise a close error is returned.
 */
static inline int
ub320i_transport_i2c_write_gated(const struct ub320i_transport_io *io,
				 ub320i_transport_u8 address_byte,
				 ub320i_transport_u8 reg,
				 const ub320i_transport_u8 *data,
				 ub320i_transport_u8 data_length)
{
	const ub320i_transport_u8 gate_open = 0x01;
	const ub320i_transport_u8 gate_close = 0x00;
	int write_ret;
	int close_ret;

	if (!io || !io->control_in || !data || data_length == 0 ||
	    data_length > UB320I_I2C_MAX_WRITE_BYTES)
		return -EINVAL;

	write_ret = ub320i_transport_i2c_write(io,
					       UB320I_REQ_I2C_WRITE_NO_STOP,
					       0xee, 0x02,
					       &gate_open, 1);
	if (write_ret)
		return write_ret;

	write_ret = ub320i_transport_i2c_write(io, UB320I_REQ_I2C_WRITE,
					       address_byte, reg,
					       data, data_length);
	close_ret = ub320i_transport_i2c_write(io, UB320I_REQ_I2C_WRITE,
					       0xee, 0x02,
					       &gate_close, 1);

	return write_ret ? write_ret : close_ret;
}

#define UB320I_TUNER_INIT_REGISTER_COUNT 8u
#define UB320I_TUNER_ENCODED_ADDRESS 0xc0u

struct ub320i_tuner_init_register {
	ub320i_transport_u8 reg;
	ub320i_transport_u8 value;
};

/* Exact register/value sequence from Windows driver VA 0x1AD80. */
static const struct ub320i_tuner_init_register ub320i_tuner_init_registers[
		UB320I_TUNER_INIT_REGISTER_COUNT] = {
	{ 0x00, 0x10 },
	{ 0x01, 0xf1 },
	{ 0x02, 0xd8 },
	{ 0x03, 0x9d },
	{ 0x04, 0x09 },
	{ 0x05, 0x70 },
	{ 0x06, 0x67 },
	{ 0x07, 0xa0 },
};

/*
 * One exact tuner initialization pass. Each byte is individually bracketed
 * by the observed 0xEE:0x02 gate transaction. No probe/startup path calls
 * this helper directly; the source-recovered secondary-startup helper below
 * invokes it after its separate 0xEE register writes.
 */
static inline int
ub320i_transport_tuner_initialize(const struct ub320i_transport_io *io)
{
	unsigned int i;

	if (!io || !io->control_in)
		return -EINVAL;

	for (i = 0; i < UB320I_TUNER_INIT_REGISTER_COUNT; i++) {
		const struct ub320i_tuner_init_register *entry =
			&ub320i_tuner_init_registers[i];
		ub320i_transport_u8 value = entry->value;
		int ret;

		ret = ub320i_transport_i2c_write_gated(
			io, UB320I_TUNER_ENCODED_ADDRESS,
			entry->reg, &value, 1);
		if (ret)
			return ret;
	}

	return 0;
}



/*
 * One invocation of the reconstructed secondary startup helper at VA
 * 0x1A6C4 for device index zero.
 *
 * The first group writes 19 registers directly to encoded address byte 0xEE.
 * The second group writes eight registers to encoded address byte 0xC0 through
 * the observed 0xEE:0x02 gate sequence.
 *
 * The KWorld main routine invokes this helper from more than one call site.
 * This function represents exactly one invocation; it deliberately does not
 * include the surrounding GPIO/capability flow or decide how many times the
 * caller should invoke it.
 */
static inline int
ub320i_transport_secondary_startup_helper(
		const struct ub320i_transport_io *io)
{
	static const struct {
		ub320i_transport_u8 reg;
		ub320i_transport_u8 value;
	} ee_init[] = {
		{ 0x01, 0x01 },
		{ 0x05, 0x01 },
		{ 0x06, 0x70 },
		{ 0x4d, 0x08 },
		{ 0xa1, 0x40 },
		{ 0xa5, 0x4c },
		{ 0xac, 0x01 },
		{ 0xad, 0x00 },
		{ 0xae, 0x43 },
		{ 0xaf, 0x03 },
		{ 0xb9, 0xd9 },
		{ 0xbd, 0xe9 },
		{ 0xc0, 0x1c },
		{ 0xc4, 0x20 },
		{ 0xc5, 0x03 },
		{ 0x08, 0x29 },
		{ 0x09, 0x11 },
		{ 0x01, 0x02 },
		{ 0x15, 0x00 },
	};
	unsigned int i;
	int ret;

	if (!io || !io->control_in)
		return -EINVAL;

	for (i = 0; i < sizeof(ee_init) / sizeof(ee_init[0]); i++) {
		ret = ub320i_transport_i2c_write(io, UB320I_REQ_I2C_WRITE,
						 0xee, ee_init[i].reg,
						 &ee_init[i].value, 1);
		if (ret)
			return ret;

		/* The Windows helper sleeps after the first and eighteenth writes. */
		if ((i == 0 || i == 17) && io->delay_ms)
			io->delay_ms(io->context, 10);
	}

	ret = ub320i_transport_tuner_initialize(io);
	if (ret)
		return ret;

	return 0;
}

#endif /* UB320I_TRANSPORT_H */
