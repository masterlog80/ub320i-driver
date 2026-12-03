/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STARTUP_H
#define UB320I_STARTUP_H

/*
 * Mockable reconstruction of the captured UB320-i type-0x11/0x16 startup
 * control flow. The caller owns the explicit opt-in gate; this header never
 * runs from USB probe by itself.
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

#include "ub320i_transport.h"
#include "ub320i_crypto.h"

#define UB320I_STARTUP_DEVICE_TYPE_11 0x11u
#define UB320I_STARTUP_DEVICE_TYPE_16 0x16u

#define UB320I_STARTUP_CAPABILITY_ADDRESS 0x5au
#define UB320I_STARTUP_CAPABILITY_REGISTER 0x09u

#define UB320I_STARTUP_STATE_BIT_A 0x02u
#define UB320I_STARTUP_STATE_BIT_B 0x10u

#define UB320I_STARTUP_GPIO_READBACK_MAX 16u

struct ub320i_startup_report {
	ub320i_transport_u8 capability_supported;
	ub320i_transport_u8 capability_value;
	ub320i_transport_u8 capability_attempts;
	int capability_last_error;
	ub320i_transport_u8 helper_invocations;
	ub320i_transport_u8 recovery_path_used;
	ub320i_transport_u8 gpio_readback_count;
	ub320i_transport_u8 gpio_readbacks[UB320I_STARTUP_GPIO_READBACK_MAX];
	int helper_results[2];
};

/*
 * Reproduce the ten-attempt capability check at VA 0x1A648 for device index
 * zero. A status mismatch is an expected, non-fatal capability result: the
 * Windows startup routine continues with the capability flag clear. Transport
 * errors are also retried and reported, but do not abort the outer startup --
 * except that a removed device (-ENODEV/-ESHUTDOWN) stops the probe at once
 * and is returned to the caller.
 */
static inline int
ub320i_transport_capability_probe(const struct ub320i_transport_io *io,
				  struct ub320i_startup_report *report)
{
	ub320i_transport_u8 value = 0;
	unsigned int attempt;
	int ret = -EREMOTEIO;

	if (!io || !io->control_in || !io->delay_ms || !report)
		return -EINVAL;

	report->capability_supported = 0;
	report->capability_value = 0;
	report->capability_attempts = 0;
	report->capability_last_error = -EREMOTEIO;

	for (attempt = 0; attempt < UB320I_RETRY_MAX_ATTEMPTS; attempt++) {
		ret = ub320i_transport_i2c_read(io,
						UB320I_STARTUP_CAPABILITY_ADDRESS,
						UB320I_STARTUP_CAPABILITY_REGISTER,
						0, &value, 1);
		report->capability_attempts = (ub320i_transport_u8)(attempt + 1u);
		report->capability_last_error = ret;
		if (!ret) {
			report->capability_supported = 1;
			report->capability_value = value;
			return 0;
		}
		/* A removed device is not a "capability absent" result. */
		if (ub320i_error_is_device_gone(ret))
			return ret;
		if (attempt + 1u < UB320I_RETRY_MAX_ATTEMPTS)
			io->delay_ms(io->context, UB320I_RETRY_DELAY_MS);
	}

	/* The original caller records capability=false and keeps initializing. */
	return 0;
}

static inline int
ub320i_startup_gpio(const struct ub320i_transport_io *io,
		    struct ub320i_startup_report *report,
		    ub320i_transport_u8 value,
		    ub320i_transport_u8 mask)
{
	ub320i_transport_u8 readback;
	int ret;

	ret = ub320i_transport_gpio_update(io, value, mask, &readback);
	if (ret)
		return ret;

	if (report->gpio_readback_count < UB320I_STARTUP_GPIO_READBACK_MAX)
		report->gpio_readbacks[report->gpio_readback_count++] = readback;
	return 0;
}

/* Exact index-zero mode helper at VA 0x162C8. */
static inline int
ub320i_transport_gpio_mode(const struct ub320i_transport_io *io,
			   struct ub320i_startup_report *report,
			   int nonzero_mode)
{
	int ret;

	if (!io || !io->control_in || !io->delay_ms || !report)
		return -EINVAL;

	if (nonzero_mode) {
		ret = ub320i_startup_gpio(io, report, 0x00, 0x0c);
		if (ret)
			return ret;
		io->delay_ms(io->context, 80);
		ret = ub320i_startup_gpio(io, report, 0xf4, 0xf4);
		if (ret)
			return ret;
		io->delay_ms(io->context, 100);
		return 0;
	}

	ret = ub320i_startup_gpio(io, report, 0x00, 0x04);
	if (ret)
		return ret;
	io->delay_ms(io->context, 30);
	return ub320i_startup_gpio(io, report, 0x00, 0xf0);
}

/* Captured type-0x11, device-index-zero GPIO pulse group. */
static inline int
ub320i_transport_type11_gpio_pulse(
		const struct ub320i_transport_io *io,
		struct ub320i_startup_report *report)
{
	static const ub320i_transport_u8 values[] = { 0xff, 0x00, 0xff };
	unsigned int i;
	int ret;

	if (!io || !io->control_in || !io->delay_ms || !report)
		return -EINVAL;

	for (i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		ret = ub320i_startup_gpio(io, report, values[i], 0x10);
		if (ret)
			return ret;
		io->delay_ms(io->context, 50);
	}
	return 0;
}

/*
 * Reconstruct the known main-startup segment at VA 0x164DC:
 * initial GPIO mode, optional type-0x11 pulse, capability check, helper call,
 * and the conditional GPIO recovery phase plus second helper call.
 *
 * state_flags corresponds to the byte at Windows device-extension +0x619.
 * Linux currently has no established source for that state byte; pass zero
 * unless a future implementation derives it from verified Linux state.
 */
static inline int
ub320i_transport_run_startup(const struct ub320i_transport_io *io,
			     ub320i_transport_u8 device_type,
			     ub320i_transport_u8 state_flags,
			     struct ub320i_startup_report *report)
{
	int ret;

	if (!io || !io->control_in || !io->delay_ms || !report)
		return -EINVAL;
	if (device_type != UB320I_STARTUP_DEVICE_TYPE_11 &&
	    device_type != UB320I_STARTUP_DEVICE_TYPE_16)
		return -ENODEV;

	*report = (struct ub320i_startup_report) { 0 };

	ret = ub320i_transport_gpio_mode(io, report, 1);
	if (ret)
		return ret;

	if (device_type != UB320I_STARTUP_DEVICE_TYPE_16) {
		ret = ub320i_transport_type11_gpio_pulse(io, report);
		if (ret)
			return ret;
	}

	/* A failed capability check is expected and does not stop startup. */
	ret = ub320i_transport_capability_probe(io, report);
	if (ret)
		return ret;

	/* Main call site 1: recovery is conditional on this helper failing. */
	ret = ub320i_transport_secondary_startup_helper(io);
	report->helper_results[0] = ret;
	report->helper_invocations = 1;
	if (!ret)
		return 0;

	report->recovery_path_used = 1;

	/* Fallback GPIO phase between the two helper call sites. */
	ret = ub320i_transport_gpio_mode(io, report, 0);
	if (ret)
		return ret;

	ret = ub320i_startup_gpio(io, report, 0x08, 0x08);
	if (ret)
		return ret;
	io->delay_ms(io->context, 200);

	ret = ub320i_transport_gpio_mode(io, report, 1);
	if (ret)
		return ret;

	/* Main call site 2: only reached when call site 1 failed. */
	ret = ub320i_transport_secondary_startup_helper(io);
	report->helper_results[1] = ret;
	report->helper_invocations = 2;
	if (!ret)
		return 0;

	/* The vendor failure path always runs mode zero before optional recovery. */
	ret = ub320i_transport_gpio_mode(io, report, 0);
	if (ret)
		return ret;

	if ((state_flags & (UB320I_STARTUP_STATE_BIT_A |
			    UB320I_STARTUP_STATE_BIT_B)) ==
	    (UB320I_STARTUP_STATE_BIT_A | UB320I_STARTUP_STATE_BIT_B)) {
		ret = ub320i_startup_gpio(io, report, 0x08, 0x08);
		if (ret)
			return ret;
		io->delay_ms(io->context, 1000);
	}

	return report->helper_results[1];
}

/*
 * The post-startup 0x13 parameter block uses a per-device dynamic array
 * generated elsewhere by the Windows driver. Do not substitute the capture's
 * values: the API deliberately requires the caller to provide that array.
 */
static inline int
ub320i_transport_parameter_write(const struct ub320i_transport_io *io,
				 ub320i_transport_u16 parameter)
{
	struct ub320i_control_request request;
	ub320i_transport_u8 response[1];
	unsigned int attempt;
	int ret = -EREMOTEIO;

	if (!io || !io->control_in || !io->delay_ms)
		return -EINVAL;

	ub320i_build_parameter_write_request(&request, parameter);
	for (attempt = 0; attempt < UB320I_RETRY_MAX_ATTEMPTS; attempt++) {
		ret = io->control_in(io->context, &request, response,
				     sizeof(response));
		if (ret == 1 && response[0] == UB320I_I2C_STATUS_OK)
			return 0;
		if (ret >= 0)
			ret = -EREMOTEIO;
		if (ub320i_error_is_device_gone(ret))
			return ret;
		if (attempt + 1u < UB320I_RETRY_MAX_ATTEMPTS)
			io->delay_ms(io->context, UB320I_RETRY_DELAY_MS);
	}
	return ret;
}

/*
 * Post-start arming: three request-0x13 writes with wValue 0xFFFF, about 16 ms
 * apart, sent right after the channel start and the run-bit write. The
 * Windows capture issues exactly this (and a pair of them at the end of each
 * restart cycle). On hardware, a stream that never produced a single bulk
 * completion in 90 s began delivering data within seconds of this sequence.
 * The request reuses the proven 0x13 write: wValue is the parameter, wIndex 0,
 * wLength 1, reply byte 0x01. What the value means to the chip is not known.
 */
#define UB320I_STREAM_ARM_VALUE   0xFFFFu
#define UB320I_STREAM_ARM_COUNT   3u
#define UB320I_STREAM_ARM_GAP_MS  16u

static inline int
ub320i_transport_stream_arm(const struct ub320i_transport_io *io)
{
	unsigned int i;
	int ret;

	if (!io || !io->control_in || !io->delay_ms)
		return -EINVAL;

	for (i = 0; i < UB320I_STREAM_ARM_COUNT; i++) {
		if (i)
			io->delay_ms(io->context, UB320I_STREAM_ARM_GAP_MS);
		ret = ub320i_transport_parameter_write(io,
						       UB320I_STREAM_ARM_VALUE);
		if (ret)
			return ret;
	}
	return 0;
}

/*
 * Send the 16 dynamic bRequest=0x13 entries and four repeat entries. The
 * first 30 ms delay is present at the captured Windows call site. This helper
 * is intentionally separate from run_startup() because the dynamic array and
 * its derivation inputs are not available in the Linux driver yet.
 */
static inline int
ub320i_transport_parameter_initialize(
		const struct ub320i_transport_io *io,
		const ub320i_transport_u8 high_bytes[16],
		ub320i_transport_u8 repeat_high_byte)
{
	unsigned int i;
	int ret;

	if (!io || !io->control_in || !io->delay_ms || !high_bytes)
		return -EINVAL;

	io->delay_ms(io->context, 30);
	for (i = 0; i < 16; i++) {
		ret = ub320i_transport_parameter_write(
			io, ((ub320i_transport_u16)high_bytes[i] << 8) |
			    ub320i_crypto_parameter_low_byte(i));
		if (ret)
			return ret;
	}

	for (i = 0; i < 4; i++) {
		ret = ub320i_transport_parameter_write(
			io, ((ub320i_transport_u16)repeat_high_byte << 8) | 0x1e);
		if (ret)
			return ret;
	}

	return 0;
}

#endif /* UB320I_STARTUP_H */
