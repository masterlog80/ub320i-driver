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
#include <linux/types.h>
typedef u8 ub320i_transport_u8;
typedef u16 ub320i_transport_u16;
#else
#include <errno.h>
#include <stdint.h>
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

#endif /* UB320I_TRANSPORT_H */
