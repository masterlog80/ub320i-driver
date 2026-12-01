/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_PROTOCOL_H
#define UB320I_PROTOCOL_H

/*
 * Pure UB320-i USB setup-packet builders.
 *
 * This header deliberately has no USB I/O, delay, retry loop, or hardware
 * side effect. It is shared by the kernel module and a host-side unit test so
 * the eight setup bytes can be checked before any operational request is sent.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_u8;
typedef u16 ub320i_u16;
#else
#include <errno.h>
#include <stdint.h>
typedef uint8_t ub320i_u8;
typedef uint16_t ub320i_u16;
#endif

#define UB320I_USB_VENDOR_IN_DEVICE  0xc0u

#define UB320I_REQ_I2C_READ           0x02u
#define UB320I_REQ_REGISTER_READ      0x17u
#define UB320I_REQ_PARAMETER_WRITE    0x13u
#define UB320I_REQ_I2C_WRITE          0x03u
#define UB320I_REQ_GPIO_UPDATE        0x08u
#define UB320I_REQ_I2C_WRITE_NO_STOP  0x14u
#define UB320I_REQ_DEVICE_CONFIG_READ 0x0cu

#define UB320I_DEVICE_CONFIG_SIZE     58u

#define UB320I_I2C_STATUS_OK          0x01u
#define UB320I_I2C_MAX_WRITE_BYTES    2u
#define UB320I_I2C_MAX_READ_BYTES     2u
#define UB320I_RETRY_MAX_ATTEMPTS     10u
#define UB320I_RETRY_DELAY_MS         10u

/* CPU-endian USB request fields passed to usb_control_msg(). */
struct ub320i_control_request {
	ub320i_u8 request;
	ub320i_u16 value;
	ub320i_u16 index;
	ub320i_u16 length;
};

static inline void
ub320i_build_request(struct ub320i_control_request *request,
		     ub320i_u8 request_id, ub320i_u16 value,
		     ub320i_u16 index, ub320i_u16 length)
{
	request->request = request_id;
	request->value = value;
	request->index = index;
	request->length = length;
}

/* Serialize the same fields into the eight USB setup bytes for unit tests. */
static inline void
ub320i_serialize_request(const struct ub320i_control_request *request,
			 ub320i_u8 setup[8])
{
	setup[0] = UB320I_USB_VENDOR_IN_DEVICE;
	setup[1] = request->request;
	setup[2] = (ub320i_u8)(request->value & 0xffu);
	setup[3] = (ub320i_u8)(request->value >> 8);
	setup[4] = (ub320i_u8)(request->index & 0xffu);
	setup[5] = (ub320i_u8)(request->index >> 8);
	setup[6] = (ub320i_u8)(request->length & 0xffu);
	setup[7] = (ub320i_u8)(request->length >> 8);
}

/* ASV5211 GPIO encoding: low byte=value, high byte=mask. */
static inline ub320i_u16
ub320i_gpio_value_mask(ub320i_u8 value, ub320i_u8 mask)
{
	return (ub320i_u16)value | ((ub320i_u16)mask << 8);
}

static inline void
ub320i_build_gpio_request(struct ub320i_control_request *request,
			  ub320i_u8 value, ub320i_u8 mask)
{
	ub320i_build_request(request, UB320I_REQ_GPIO_UPDATE,
			     ub320i_gpio_value_mask(value, mask), 0, 1);
}

/* Register-read helper: one leading status byte plus requested data bytes. */
/* Captured read-only device configuration request: C0 0C 0000 0000 3A00. */
static inline void
ub320i_build_device_config_read_request(
                struct ub320i_control_request *request)
{
        ub320i_build_request(request, UB320I_REQ_DEVICE_CONFIG_READ,
                             0, 0, UB320I_DEVICE_CONFIG_SIZE);
}

static inline void
ub320i_build_register_read_request(struct ub320i_control_request *request,
				   ub320i_u8 reg,
				   ub320i_u8 data_length)
{
	ub320i_build_request(request, UB320I_REQ_REGISTER_READ, reg, 0,
			     (ub320i_u16)data_length + 1u);
}

/*
 * KWorld's 0x03/0x14 write-shaped requests are vendor-IN control transfers.
 * Data bytes are copied into setup wIndex (low byte first); there is no USB
 * OUT data-stage payload. Return 0 or -1 for an unsupported/invalid length.
 */
static inline int
ub320i_build_i2c_write_request(struct ub320i_control_request *request,
			       ub320i_u8 request_id,
			       ub320i_u8 address_byte, ub320i_u8 reg,
			       const ub320i_u8 *data,
			       ub320i_u8 data_length)
{
	ub320i_u16 index;

	if (!request || !data || data_length == 0 ||
	    data_length > UB320I_I2C_MAX_WRITE_BYTES ||
	    (request_id != UB320I_REQ_I2C_WRITE &&
	     request_id != UB320I_REQ_I2C_WRITE_NO_STOP))
		return -1;

	index = data[0];
	if (data_length == 2)
		index |= (ub320i_u16)data[1] << 8;

	ub320i_build_request(request, request_id,
			     ((ub320i_u16)reg << 8) | address_byte,
			     index, (ub320i_u16)data_length + 1u);
	return 0;
}

static inline int
ub320i_build_i2c_write_no_stop_request(
		struct ub320i_control_request *request,
		ub320i_u8 address_byte, ub320i_u8 reg,
		const ub320i_u8 *data, ub320i_u8 data_length)
{
	return ub320i_build_i2c_write_request(request,
					      UB320I_REQ_I2C_WRITE_NO_STOP,
					      address_byte, reg, data,
					      data_length);
}

/*
 * I2C-shaped vendor-IN read. The encoded address byte is the low wValue byte,
 * register is the high byte, and the response begins with a status byte.
 */
static inline void
ub320i_build_i2c_read_request(struct ub320i_control_request *request,
			      ub320i_u8 address_byte, ub320i_u8 reg,
			      ub320i_u16 index, ub320i_u8 data_length)
{
	ub320i_build_request(request, UB320I_REQ_I2C_READ,
			     ((ub320i_u16)reg << 8) | address_byte,
			     index, (ub320i_u16)data_length + 1u);
}

/* The 0x13 initialization request carries its parameter in wValue. */
static inline void
ub320i_build_parameter_write_request(struct ub320i_control_request *request,
				     ub320i_u16 parameter)
{
	ub320i_build_request(request, UB320I_REQ_PARAMETER_WRITE,
			     parameter, 0, 1);
}

/* I2C reads require a complete leading status byte of 0x01. */
static inline int
ub320i_i2c_read_response_ok(const ub320i_u8 *response,
			    ub320i_u16 response_length,
			    ub320i_u8 requested_data_length)
{
	if (!response || requested_data_length == 0 ||
	    response_length != (ub320i_u16)requested_data_length + 1u)
		return 0;

	return response[0] == UB320I_I2C_STATUS_OK;
}

/*
 * Parse the three-byte register-2 response used to identify ASV5211 variants.
 * A valid device ID is not accepted unless the leading status byte is 0x01.
 */
static inline int
ub320i_parse_chip_id_response(const ub320i_u8 *response,
                              ub320i_u16 response_length,
                              ub320i_u8 *device_type)
{
        if (!response || !device_type || response_length != 3u)
                return -EINVAL;

        *device_type = 0;
        if (response[0] != UB320I_I2C_STATUS_OK)
                return -EREMOTEIO;

        if (response[2] != 0x52u ||
            (response[1] != 0x11u && response[1] != 0x16u))
                return -ENODEV;

        *device_type = response[1];
        return 0;
}

/*
 * 0x03/0x14 write replies are status-prefixed: one status byte (0x01) plus
 * data_length bytes. (The 0x08 GPIO reply, by contrast, is a raw readback
 * byte with no status prefix.)
 */
static inline int
ub320i_i2c_write_response_ok(const ub320i_u8 *response,
			     ub320i_u16 response_length,
			     ub320i_u8 requested_data_length)
{
	if (!response || requested_data_length == 0 ||
	    requested_data_length > UB320I_I2C_MAX_WRITE_BYTES ||
	    response_length != (ub320i_u16)requested_data_length + 1u)
		return 0;

	return response[0] == UB320I_I2C_STATUS_OK;
}

/*
 * Errors that mean the device has gone away. Retrying cannot succeed, so the
 * retry loops stop immediately instead of sleeping and re-issuing requests
 * (each of which can otherwise cost a full USB timeout) against a removed
 * device.
 */
static inline int
ub320i_error_is_device_gone(int err)
{
	return err == -ENODEV || err == -ESHUTDOWN;
}

/*
 * Errors that can legitimately be reported for a control transfer that
 * triggers an immediate device reset/re-enumeration. Used only for the final
 * firmware segment, whose success is confirmed by the warm-ID re-enumeration
 * rather than by the transfer status (load_firmware.py applies the same
 * tolerance to the final segment).
 */
static inline int
ub320i_error_is_reset_in_flight(int err)
{
	return ub320i_error_is_device_gone(err) || err == -EPROTO ||
	       err == -EPIPE || err == -ETIMEDOUT || err == -ECONNRESET;
}

#endif /* UB320I_PROTOCOL_H */
