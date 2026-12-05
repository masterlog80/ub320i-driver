// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * KWorld UB320-i / AsicEN ASV5211: verified cold-boot firmware loader.
 *
 * This implements the captured cold-device firmware upload and a read-only
 * warm-device chip-ID request. The reconstructed GPIO/capability/secondary-
 * helper startup segment is strictly opt-in via enable_startup=false by
 * default. No DVB frontend is registered.
 */
#include <linux/capability.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/usb.h>
#include <linux/workqueue.h>

#include "ub320i_protocol.h"
#include "ub320i_firmware.h"
#include "ub320i_transport.h"
#include "ub320i_startup.h"
#include "ub320i_bridge.h"
#include "ub320i_tuner.h"
#include "ub320i_frontend_status.h"
#include "ub320i_stream_runtime.h"
#include "ub320i_stream_mode.h"
#include "ub320i_dvb_frontend.h"
#include "ub320i_dvb_core.h"
#include "ub320i_dvb_gate.h"
#include "ub320i_stream_queue.h"
#include "ub320i_bulk_urb.h"
#include "ub320i_bulk_pipeline.h"
#include "ub320i_crypto_session.h"
#include "ub320i_crypto_session_transport.h"
#include "ub320i_tune_debug.h"
#include "ub320i_crypto_pipeline.h"
#include "ub320i_stream_lifecycle.h"
#include "ub320i_pid_property.h"
#include "ub320i_pid_list_property.h"
#include "ub320i_callback_recovery.h"
#include "ub320i_callback_buffer.h"
#include "ub320i_callback_channel.h"
#include "ub320i_callback_predicate.h"
#include "ub320i_callback_executor.h"
#include "ub320i_callback_handler.h"
#include "ub320i_ts_packet.h"
#include "ub320i_ts_monitor.h"
#include "ub320i_ts_sink.h"
#include "ub320i_keyring.h"

#define UB320I_VENDOR_ID          0x1738
#define UB320I_BOOTLOADER_PRODUCT 0x5211
#define UB320I_WARM_VENDOR_ID     0x1b80
#define UB320I_WARM_PRODUCT       0xb320

#define UB320I_REGISTER_CHIP_ID   0x02
#define UB320I_REGISTER_TIMEOUT   1000

#define UB320I_FIRMWARE_NAME      "ub320i.fw"
#define UB320I_CONTROL_TIMEOUT   5000

/*
 * Startup GPIO/I2C operations are opt-in and remain off for normal binding.
 * Enable only for a deliberate, reviewed hardware bring-up.
 */
static bool ub320i_enable_startup;
module_param_named(enable_startup, ub320i_enable_startup, bool, 0444);
MODULE_PARM_DESC(enable_startup,
		 "Enable captured UB320-i GPIO/I2C startup sequence on the warm device (default: false)");

/* Separate experimental gate; registration and feed activation are manual. */
static bool ub320i_enable_dvb;
module_param_named(enable_dvb, ub320i_enable_dvb, bool, 0444);
MODULE_PARM_DESC(enable_dvb,
		 "Allow manual experimental DVB registration after startup and session preparation (default: false)");

/*
 * Diagnostic tune/lock control. Off by default. When enabled it creates a
 * root-only "tune" attribute that programs one table channel and polls the
 * vendor lock predicate; it never starts a stream. See ub320i_tune_debug.h.
 */
static bool ub320i_enable_debug_tune;
module_param_named(enable_debug_tune, ub320i_enable_debug_tune, bool, 0444);
MODULE_PARM_DESC(enable_debug_tune,
		 "Create a root-only sysfs 'tune' control to program one channel and read lock status after startup (default: false)");

/*
 * Optional read-only EEPROM identity check. This uses only the captured 0x0C
 * vendor-IN request and validates the status, magic, VID and PID before
 * reporting success. The EEPROM payload and derived device-information bytes
 * are never logged. Disabled by default so ordinary binding remains minimal.
 */
static bool ub320i_enable_readonly_config_probe = true;
module_param_named(readonly_config_probe,
		   ub320i_enable_readonly_config_probe, bool, 0444);
MODULE_PARM_DESC(readonly_config_probe,
		 "Read and validate the warm-device EEPROM identity using read-only request 0x0C (default: true)");

/*
 * Optional read-only type-0x11 capability diagnostic. This repeats the
 * captured request-0x02 read (address byte 0x5A, register 0x09) up to the
 * vendor's ten-attempt limit. It reports only the two-byte status/value
 * response; it does not interpret an unsupported status as a transport
 * failure and never enters the GPIO/I2C-write startup path.
 */
static bool ub320i_enable_readonly_capability_probe;
module_param_named(readonly_capability_probe,
		   ub320i_enable_readonly_capability_probe, bool, 0444);
MODULE_PARM_DESC(readonly_capability_probe,
		 "Repeat the captured read-only type-0x11 capability request 0x02 (default: false)");

/*
 * Operational transport adapter.
 *
 * These functions are used only after the explicit enable_startup parameter
 * has opted the warm-device probe into the captured startup sequence. They
 * provide a DMA-safe USB boundary; all requests are vendor IN and the
 * 0x03/0x14 write data remains in setup wIndex.
 */
static int ub320i_usb_control_in(void *context,
				 const struct ub320i_control_request *request,
				 u8 *response, u16 response_capacity)
{
	struct usb_device *udev = context;
	u8 *buffer;
	int ret;

	if (!udev || !request || !response ||
	    request->length > response_capacity)
		return -EINVAL;

	buffer = kmalloc(request->length, GFP_KERNEL);
	if (!buffer)
		return -ENOMEM;

	ret = usb_control_msg(udev, usb_rcvctrlpipe(udev, 0),
			      request->request,
			      USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE,
			      request->value, request->index,
			      buffer, request->length, UB320I_REGISTER_TIMEOUT);
	if (ret > 0 && ret <= response_capacity)
		memcpy(response, buffer, ret);

	kfree(buffer);
	return ret;
}

static void ub320i_usb_delay_ms(void *context, unsigned int milliseconds)
{
	(void)context;
	msleep(milliseconds);
}

static int __maybe_unused
ub320i_protocol_gpio_update(struct usb_device *udev, u8 value, u8 mask,
			    u8 *readback)
{
	const struct ub320i_transport_io io = {
		.context = udev,
		.control_in = ub320i_usb_control_in,
		.delay_ms = ub320i_usb_delay_ms,
	};

	return ub320i_transport_gpio_update(&io, value, mask, readback);
}

static int __maybe_unused
ub320i_protocol_i2c_write(struct usb_device *udev, u8 request_id,
			   u8 address_byte, u8 reg, const u8 *data,
			   u8 data_length)
{
	const struct ub320i_transport_io io = {
		.context = udev,
		.control_in = ub320i_usb_control_in,
		.delay_ms = ub320i_usb_delay_ms,
	};

	return ub320i_transport_i2c_write(&io, request_id, address_byte,
					  reg, data, data_length);
}

static int __maybe_unused
ub320i_protocol_i2c_write_gated(struct usb_device *udev, u8 address_byte,
				u8 reg, const u8 *data, u8 data_length)
{
	const struct ub320i_transport_io io = {
		.context = udev,
		.control_in = ub320i_usb_control_in,
		.delay_ms = ub320i_usb_delay_ms,
	};

	return ub320i_transport_i2c_write_gated(&io, address_byte, reg,
						data, data_length);
}

static int __maybe_unused
ub320i_protocol_secondary_startup_helper(struct usb_device *udev)
{
	const struct ub320i_transport_io io = {
		.context = udev,
		.control_in = ub320i_usb_control_in,
		.delay_ms = ub320i_usb_delay_ms,
	};

	return ub320i_transport_secondary_startup_helper(&io);
}

/*
 * usb_control_msg() requires a DMA-capable data buffer. request_firmware()
 * does not promise that fw->data is DMA-capable; for this image it can be
 * vmalloc-backed. Copy each (at most 4 KiB) segment into kmalloc memory
 * before submitting it to the USB host controller.
 */
/*
 * The cold-device probe must not perform synchronous firmware I/O on the
 * USB hub-event path. This per-interface context is devm-allocated and stays
 * alive until disconnect has synchronously cancelled the worker. The USB
 * device reference remains held for the same interval.
 */
struct ub320i_fw_context {
	struct work_struct firmware_work;
	struct work_struct warm_work;
	struct workqueue_struct *workqueue;
	struct usb_interface *intf;
	struct usb_device *udev;
	u8 device_type;
	bool run_readonly_config_probe;
	bool run_readonly_capability_probe;
	bool run_startup;
	bool startup_complete;
	bool issue_opaque_12;
	struct mutex state_lock;
	struct ub320i_transport_io transport;
	struct ub320i_dvb_core dvb_core;
	bool dvb_registered;
	bool dvb_attr_created;
	bool tune_attr_created;
	bool stats_attr_created;
	struct ub320i_tune_debug_result tune_result;
	int firmware_status;
	unsigned int firmware_attempts;
	bool firmware_status_attr_created;
	bool firmware_retry_attr_created;
	struct key *ap_key_ref;
	bool ap_key_attr_created;
	bool state_attr_created;
	bool session_attr_created;
	bool device_config_valid;
	u8 device_config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE];
	bool session_valid;
	struct ub320i_crypto_session session;
};

static ssize_t firmware_status_show(struct device *dev,
					 struct device_attribute *attr,
					 char *buf)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	int status;
	unsigned int attempts;

	(void)attr;
	if (!context)
		return -ENODEV;

	mutex_lock(&context->state_lock);
	status = context->firmware_status;
	attempts = context->firmware_attempts;
	mutex_unlock(&context->state_lock);

	if (status == -EINPROGRESS)
		return sysfs_emit(buf, "state=uploading attempts=%u\n",
				  attempts);
	if (!status)
		return sysfs_emit(buf, "state=uploaded attempts=%u\n",
				  attempts);
	return sysfs_emit(buf, "state=failed error=%d attempts=%u\n",
			  status, attempts);
}
static DEVICE_ATTR_RO(firmware_status);

static ssize_t firmware_retry_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	int previous_status;
	int ret = 0;

	(void)attr;
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!context)
		return -ENODEV;
	if (!sysfs_streq(buf, "retry"))
		return -EINVAL;

	mutex_lock(&context->state_lock);
	previous_status = context->firmware_status;
	if (previous_status == -EINPROGRESS)
		ret = -EBUSY;
	else if (!previous_status)
		ret = -EALREADY;
	else
		context->firmware_status = -EINPROGRESS;
	mutex_unlock(&context->state_lock);
	if (ret)
		return ret;

	if (!queue_work(context->workqueue, &context->firmware_work)) {
		mutex_lock(&context->state_lock);
		if (context->firmware_status == -EINPROGRESS)
			context->firmware_status = previous_status;
		mutex_unlock(&context->state_lock);
		return -EBUSY;
	}
	return count;
}
static DEVICE_ATTR_WO(firmware_retry);

/*
 * Load a pre-provisioned logon key from the writing process's keyrings.
 * This sysfs store runs synchronously in the writer's task context; never
 * move request_key() into probe or the warm-device workqueue, whose
 * credentials do not belong to the provisioning process.
 */
static ssize_t ap_key_store(struct device *dev,
			    struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	struct key *key = NULL;
	int ret = 0;

	(void)attr;
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!context)
		return -ENODEV;

	if (sysfs_streq(buf, "clear")) {
		mutex_lock(&context->state_lock);
		key = context->ap_key_ref;
		context->ap_key_ref = NULL;
		ub320i_crypto_session_destroy(&context->session);
		context->session_valid = false;
		mutex_unlock(&context->state_lock);
		if (key)
			key_put(key);
		return count;
	}
	if (!sysfs_streq(buf, "load"))
		return -EINVAL;

	key = ub320i_keyring_request_ap_key();
	if (IS_ERR(key))
		return PTR_ERR(key);

	mutex_lock(&context->state_lock);
	if (context->ap_key_ref) {
		ret = -EALREADY;
	} else {
		context->ap_key_ref = key;
		key = NULL;
	}
	mutex_unlock(&context->state_lock);

	if (key)
		key_put(key);
	if (ret)
		return ret;

	dev_info(dev,
		 "AP-key logon key reference provisioned; key bytes remain kernel-only\n");
	return count;
}

static ssize_t state_show(struct device *dev,
			  struct device_attribute *attr, char *buf)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	bool have_key, have_config, have_session;
	bool startup_complete, dvb_registered, issue_opaque_12;
	u8 device_type;

	(void)attr;
	if (!context)
		return -ENODEV;

	mutex_lock(&context->state_lock);
	have_key = context->ap_key_ref != NULL;
	have_config = context->device_config_valid;
	have_session = context->session_valid;
	startup_complete = context->startup_complete;
	dvb_registered = context->dvb_registered;
	issue_opaque_12 = context->issue_opaque_12;
	device_type = context->device_type;
	mutex_unlock(&context->state_lock);

	return sysfs_emit(buf,
			  "device_type=0x%02x\nconfig=%s\nap_key=%s\nsession=%s\nstartup=%s\nrequest_0x12=%s\ndvb=%s\n",
			  device_type, have_config ? "ready" : "not-read",
			  have_key ? "provisioned" : "not-provisioned",
			  dvb_registered ? "owned-by-dvb" :
			  (have_session ? "prepared" : "not-prepared"),
			  startup_complete ? "complete" : "not-complete",
			  startup_complete ?
			  (issue_opaque_12 ? "enabled" : "not-needed") : "unknown",
			  dvb_registered ? "registered" :
			  (ub320i_enable_dvb ? "available" : "disabled"));
}
static DEVICE_ATTR_RO(state);

/*
 * Explicitly derive a software-only type-0x11 session from the validated
 * EEPROM configuration and the privileged logon-key reference. This does
 * not send request 0x13, touch the tuner/bridge, register DVB or start URBs.
 */
static ssize_t session_store(struct device *dev,
			     struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	struct ub320i_crypto_session candidate = { 0 };
	u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE] = { 0 };
	int ret;

	(void)attr;
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!context)
		return -ENODEV;

	if (sysfs_streq(buf, "clear")) {
		mutex_lock(&context->state_lock);
		if (context->dvb_registered) {
			mutex_unlock(&context->state_lock);
			return -EBUSY;
		}
		ub320i_crypto_session_destroy(&context->session);
		context->session_valid = false;
		mutex_unlock(&context->state_lock);
		return count;
	}
	if (!sysfs_streq(buf, "prepare"))
		return -EINVAL;

	mutex_lock(&context->state_lock);
	if (context->dvb_registered) {
		mutex_unlock(&context->state_lock);
		return -EBUSY;
	}
	ub320i_crypto_session_destroy(&context->session);
	context->session_valid = false;
	if (!context->device_config_valid) {
		ret = -EAGAIN;
		goto out_unlock;
	}
	if (!context->ap_key_ref) {
		ret = -ENOKEY;
		goto out_unlock;
	}

	ret = ub320i_keyring_copy_ap_key(context->ap_key_ref, ap_key);
	if (!ret)
		ret = ub320i_crypto_session_derive_random_from_config(
				&candidate, ap_key, context->device_config);
	if (!ret) {
		ub320i_crypto_session_destroy(&context->session);
		memcpy(&context->session, &candidate, sizeof(candidate));
		context->session_valid = true;
	}
out_unlock:
	mutex_unlock(&context->state_lock);
	memzero_explicit(ap_key, sizeof(ap_key));
	ub320i_crypto_session_destroy(&candidate);
	if (ret)
		return ret;

	dev_info(dev,
		 "software crypto session prepared; no device parameters or stream operations were sent\n");
	return count;
}
static DEVICE_ATTR_WO(session);
static DEVICE_ATTR_WO(ap_key);

/*
 * Register/unregister the operational DVB adapter explicitly. Registration
 * creates software DVB nodes only; the first tune and demux feed are the
 * points that issue tuner/stream control operations.
 */
static ssize_t dvb_control_store(struct device *dev,
                         struct device_attribute *attr,
                         const char *buf, size_t count)
{
        struct usb_interface *intf = to_usb_interface(dev);
        struct ub320i_fw_context *context = usb_get_intfdata(intf);
        int ret;

        (void)attr;
        if (!capable(CAP_SYS_ADMIN))
                return -EPERM;
        if (!context)
                return -ENODEV;
        if (!ub320i_enable_dvb)
                return -EOPNOTSUPP;

        if (sysfs_streq(buf, "register")) {
                mutex_lock(&context->state_lock);
                ret = ub320i_dvb_registration_gate(
                                ub320i_enable_dvb, context->dvb_registered,
                                context->startup_complete,
                                context->device_config_valid,
                                context->session_valid &&
                                context->session.initialized,
                                context->device_type);
                if (!ret) {
                        ret = ub320i_dvb_core_register_operational_from_session(
                                        &context->dvb_core, intf, &intf->dev,
                                        &context->session,
                                        &context->transport,
                                        context->issue_opaque_12);
                        /* Registration transfers and wipes the prepared session. */
                        context->session_valid =
                                context->session.initialized;
                        if (!ret)
                                context->dvb_registered = true;
                }
                mutex_unlock(&context->state_lock);
                if (ret)
                        return ret;

                dev_info(dev,
                         "experimental DVB adapter registered; stream I/O waits for frontend tune/feed requests\n");
                return count;
        }

        if (sysfs_streq(buf, "unregister")) {
                mutex_lock(&context->state_lock);
                if (!context->dvb_registered) {
                        ret = -ENODEV;
                } else {
                        ret = ub320i_dvb_core_unregister(&context->dvb_core);
                        if (!ret)
                                context->dvb_registered = false;
                }
                mutex_unlock(&context->state_lock);
                if (ret)
                        return ret;
                return count;
        }

        return -EINVAL;
}
static DEVICE_ATTR_WO(dvb_control);

/*
 * Read-only stream diagnostics (present while DVB is registered). Counters
 * are racy snapshots of a running stream, which is fine for diagnosis. The
 * PAT oracle ("pat_ok") is the end-to-end check that decryption is correct.
 */
static ssize_t stream_stats_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	struct ub320i_dvb_core_stats s;
	unsigned int i;
	int ret, n;

	(void)attr;
	if (!context)
		return -ENODEV;

	mutex_lock(&context->state_lock);
	if (!context->dvb_registered) {
		mutex_unlock(&context->state_lock);
		return sysfs_emit(buf, "dvb-not-registered\n");
	}
	ret = ub320i_dvb_core_stats_snapshot(&context->dvb_core, &s);
	mutex_unlock(&context->state_lock);
	if (ret)
		return ret;

	n = sysfs_emit(buf,
		"reader_started=%d transform_mode=%d\n"
		"feed_starts=%llu feed_stops=%llu feed_start_errors=%llu feed_stop_errors=%llu last_feed_error=%d\n"
		"urbs=%llu bytes=%llu empty_urbs=%llu urb_errors=%llu last_urb_error=%d bulk_started=%d bulk_failed=%d bulk_last_status=%d\n"
		"first_urb_prefix=%*phN\n"
		"framer_records=%llu duplicated_tails=%llu discarded_bytes=%llu resynchronizations=%llu\n"
		"sink_received=%llu sink_accepted=%llu sink_rejected=%llu consumer_calls=%llu last_parse_error=%d\n"
		"ts_packets=%llu payload=%llu adaptation_only=%llu transport_error=%llu scrambled=%llu continuity_gaps=%llu repeated_cc=%llu\n"
		"pat_packets=%llu pat_start=%llu pat_ok=%llu pat_bad=%llu\n",
		s.reader_started, s.transform_mode,
		(unsigned long long)s.feed_starts,
		(unsigned long long)s.feed_stops,
		(unsigned long long)s.feed_start_errors,
		(unsigned long long)s.feed_stop_errors, s.last_feed_error,
		(unsigned long long)s.bulk.stats.urbs,
		(unsigned long long)s.bulk.stats.bytes,
		(unsigned long long)s.bulk.stats.empty_urbs,
		(unsigned long long)s.bulk.stats.errors,
		s.bulk.stats.last_error_status, s.bulk.started, s.bulk.failed,
		s.bulk.last_status,
		(int)s.bulk.stats.first_prefix_len, s.bulk.stats.first_prefix,
		(unsigned long long)s.framer_records,
		(unsigned long long)s.framer_duplicated_tails,
		(unsigned long long)s.framer_discarded_bytes,
		(unsigned long long)s.framer_resynchronizations,
		(unsigned long long)s.sink.received,
		(unsigned long long)s.sink.accepted,
		(unsigned long long)s.sink.rejected,
		(unsigned long long)s.sink.consumer_calls,
		s.sink_last_parse_error,
		(unsigned long long)s.monitor.packets,
		(unsigned long long)s.monitor.payload_packets,
		(unsigned long long)s.monitor.adaptation_only_packets,
		(unsigned long long)s.monitor.transport_error_packets,
		(unsigned long long)s.monitor.scrambled_packets,
		(unsigned long long)s.monitor.continuity_gaps,
		(unsigned long long)s.monitor.repeated_continuity,
		(unsigned long long)s.pat.pat_packets,
		(unsigned long long)s.pat.pat_start,
		(unsigned long long)s.pat.pat_start_ok,
		(unsigned long long)s.pat.pat_start_bad);
	n += sysfs_emit_at(buf, n,
		"psi_sections=%llu psi_crc_ok=%llu psi_crc_bad=%llu\n",
		(unsigned long long)s.psi.sections,
		(unsigned long long)s.psi.crc_ok,
		(unsigned long long)s.psi.crc_bad);
	n += sysfs_emit_at(buf, n, "pmt_seen=%llu pat_injected=%llu\n",
		(unsigned long long)s.pmt_seen,
		(unsigned long long)s.pat_injected);

	n += sysfs_emit_at(buf, n,
		"sink_rejected_reasons bad_message=%llu protocol=%llu other=%llu\n",
		(unsigned long long)s.sink.rejected_bad_message,
		(unsigned long long)s.sink.rejected_protocol,
		(unsigned long long)s.sink.rejected_other);
	if (s.sink.first_rejected_valid)
		n += sysfs_emit_at(buf, n, "first_rejected=%*phN\n",
				   (int)UB320I_TS_SINK_SAMPLE_BYTES,
				   s.sink.first_rejected);
	for (i = 0; i < s.sink.accepted_samples; i++)
		n += sysfs_emit_at(buf, n, "accepted_sample%u=%*phN\n", i,
				   (int)UB320I_TS_SINK_SAMPLE_BYTES,
				   s.sink.accepted_sample[i]);
	n += sysfs_emit_at(buf, n, "pids:");
	for (i = 0; i < s.sink.pid_used; i++)
		n += sysfs_emit_at(buf, n, " 0x%04x=%llu", s.sink.pid[i].pid,
				   (unsigned long long)s.sink.pid[i].count);
	n += sysfs_emit_at(buf, n, " other=%llu\n",
			   (unsigned long long)s.sink.pid_overflow);
	return n;
}
static DEVICE_ATTR_RO(stream_stats);

/*
 * Diagnostic tune/lock control (enable_debug_tune=1 only). Write a UHF
 * channel number (13-68); read back the last result. It needs completed
 * startup and refuses to run while a DVB adapter owns the transport, so it
 * can never race the frontend or the stream lifecycle. No key or session is
 * involved: only the tuner register writes and EE:32 reads are issued.
 */
static ssize_t tune_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	struct ub320i_tune_debug_result r;

	(void)attr;
	if (!context)
		return -ENODEV;

	mutex_lock(&context->state_lock);
	r = context->tune_result;
	mutex_unlock(&context->state_lock);

	if (!r.valid)
		return sysfs_emit(buf, "no-tune-yet\n");
	return sysfs_emit(buf,
			  "channel=%u frequency_khz=%u tune_error=%d read_error=%d polls=%u raw_status=%s0x%02x lock=%s\n",
			  r.channel, r.frequency_khz, r.tune_error,
			  r.read_error, r.polls, r.raw_valid ? "" : "none:",
			  r.raw_status, r.locked ? "yes" : "no");
}

static ssize_t tune_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct usb_interface *intf = to_usb_interface(dev);
	struct ub320i_fw_context *context = usb_get_intfdata(intf);
	struct ub320i_tune_debug_result r;
	unsigned int channel;
	int ret;

	(void)attr;
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!context)
		return -ENODEV;

	ret = ub320i_tune_debug_parse_channel(buf, count, &channel);
	if (ret)
		return ret;

	mutex_lock(&context->state_lock);
	if (!context->startup_complete)
		ret = -EAGAIN;
	else if (context->dvb_registered)
		ret = -EBUSY;
	else
		ret = ub320i_transport_tune_debug(
				&context->transport, channel,
				UB320I_TUNE_DEBUG_MAX_POLLS,
				UB320I_TUNE_DEBUG_POLL_MS,
				&context->tune_result);
	r = context->tune_result;
	mutex_unlock(&context->state_lock);

	if (ret) {
		dev_err(dev, "debug tune of channel %u failed: %d\n",
			channel, ret);
		return ret;
	}

	dev_info(dev,
		 "debug tune: channel=%u frequency=%u kHz polls=%u status=%s0x%02x lock=%s\n",
		 r.channel, r.frequency_khz, r.polls,
		 r.raw_valid ? "" : "none:", r.raw_status,
		 r.locked ? "yes" : "no");
	return count;
}
static DEVICE_ATTR(tune, 0600, tune_show, tune_store);


static int ub320i_read_chip_id(struct usb_interface *intf,
			       struct usb_device *udev,
			       u8 *device_type);
static int ub320i_read_device_config(
				     struct usb_interface *intf,
				     struct usb_device *udev,
				     u8 config_out[
					     UB320I_CRYPTO_DEVICE_CONFIG_SIZE]);
static void ub320i_readonly_capability_probe(struct usb_interface *intf,
					     struct usb_device *udev);

static int ub320i_upload_firmware(struct usb_device *udev,
				  const struct firmware *fw)
{
	unsigned int i;
	int ret;

	if (fw->size != UB320I_FIRMWARE_SIZE) {
		dev_err(&udev->dev,
			"firmware size mismatch: expected %u, got %zu\n",
			UB320I_FIRMWARE_SIZE, fw->size);
		return -EINVAL;
	}

	for (i = 0; i < UB320I_FW_SEGMENT_COUNT; i++) {
		const struct ub320i_fw_segment *seg = &ub320i_fw_segments[i];
		void *buf;

		buf = kmemdup(fw->data + seg->offset, seg->length, GFP_KERNEL);
		if (!buf) {
			dev_err(&udev->dev,
				"DMA buffer allocation for firmware segment %u failed\n",
				i);
			return -ENOMEM;
		}

		ret = usb_control_msg(udev, usb_sndctrlpipe(udev, 0),
				      seg->request,
				      USB_DIR_OUT | USB_TYPE_VENDOR |
				      USB_RECIP_DEVICE,
				      seg->offset, UB320I_FIRMWARE_WINDEX,
				      buf, seg->length, UB320I_CONTROL_TIMEOUT);
		kfree(buf);

		if (ret < 0) {
			/*
			 * The final segment starts the firmware, so the device may
			 * reset and drop off the bus before the control transfer
			 * completes. Success is confirmed by re-enumeration as the
			 * warm ID, not by this status (load_firmware.py applies the
			 * same tolerance to the final segment only).
			 */
			if (i == ARRAY_SIZE(ub320i_fw_segments) - 1 &&
			    ub320i_error_is_reset_in_flight(ret)) {
				dev_info(&udev->dev,
					 "final firmware segment reported %d; device is likely re-enumerating as %04x:%04x\n",
					 ret, UB320I_WARM_VENDOR_ID,
					 UB320I_WARM_PRODUCT);
				return 0;
			}
			dev_err(&udev->dev,
				"firmware segment %u (req=%02x off=%04x len=%u) failed: %d\n",
				i, seg->request, seg->offset, seg->length, ret);
			return ret;
		}
		if (ret != seg->length) {
			dev_err(&udev->dev,
				"short firmware segment %u: expected %u, got %d\n",
				i, seg->length, ret);
			return -EREMOTEIO;
		}

		dev_dbg(&udev->dev,
			"firmware segment %u transferred (%u bytes)\n",
			i, seg->length);
	}

	dev_info(&udev->dev,
		 "verified firmware uploaded (4 segments, 10240 bytes); waiting for re-enumeration as %04x:%04x\n",
		 UB320I_WARM_VENDOR_ID, UB320I_WARM_PRODUCT);
	return 0;
}

static void ub320i_firmware_work(struct work_struct *work)
{
	struct ub320i_fw_context *context =
		container_of(work, struct ub320i_fw_context, firmware_work);
	const struct firmware *fw;
	int ret;

	mutex_lock(&context->state_lock);
	context->firmware_attempts++;
	mutex_unlock(&context->state_lock);

	ret = request_firmware(&fw, UB320I_FIRMWARE_NAME, &context->intf->dev);
	if (ret) {
		dev_err(&context->intf->dev,
			"request_firmware(%s) failed in firmware worker: %d\n",
			UB320I_FIRMWARE_NAME, ret);
		goto out_status;
	}

	ret = ub320i_upload_firmware(context->udev, fw);
	release_firmware(fw);
	if (ret)
		dev_err(&context->intf->dev,
			"asynchronous firmware upload failed: %d\n", ret);

out_status:
	mutex_lock(&context->state_lock);
	context->firmware_status = ret;
	mutex_unlock(&context->state_lock);
}

/*
 * Optional EEPROM/capability diagnostics and the opt-in GPIO/secondary
 * startup sequence can perform multiple retried USB control transfers.
 * Keep all of them off usbcore's probe/hub-event path. Disconnect drains this
 * worker before its devm-owned context or USB-device reference is released.
 */
static void ub320i_warm_work(struct work_struct *work)
{
	struct ub320i_fw_context *context =
		container_of(work, struct ub320i_fw_context, warm_work);
	struct ub320i_startup_report report;
	struct ub320i_transport_io io = {
		.context = context->udev,
		.control_in = ub320i_usb_control_in,
		.delay_ms = ub320i_usb_delay_ms,
	};
	u8 device_type = 0;
	unsigned int i;
	int ret;

	ret = ub320i_read_chip_id(context->intf, context->udev,
				  &device_type);
	if (ret)
		return;
	mutex_lock(&context->state_lock);
	context->device_type = device_type;
	mutex_unlock(&context->state_lock);

	if (context->run_readonly_config_probe) {
		u8 config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE] = { 0 };

		ret = ub320i_read_device_config(context->intf, context->udev,
					       config);
		/* Never cache a response that lacks the OK status byte. */
		if (!ret && config[0] != UB320I_EEPROM_STATUS_OK) {
			dev_warn(&context->intf->dev,
				 "EEPROM configuration cache was empty or invalid; session preparation will be unavailable\n");
			ret = -EREMOTEIO;
		}
		if (!ret) {
			mutex_lock(&context->state_lock);
			memcpy(context->device_config, config, sizeof(config));
			context->device_config_valid = true;
			ub320i_crypto_session_destroy(&context->session);
			context->session_valid = false;
			mutex_unlock(&context->state_lock);
		}
		memzero_explicit(config, sizeof(config));
	}

	if (context->run_readonly_capability_probe)
		ub320i_readonly_capability_probe(context->intf, context->udev);

	if (!context->run_startup)
		return;

	dev_warn(&context->intf->dev,
		 "explicit startup enable is active; sending captured GPIO/I2C initialization requests\n");
	memset(&report, 0, sizeof(report));
	ret = ub320i_transport_run_startup(&io, context->device_type, 0,
					   &report);
	dev_info(&context->intf->dev,
		 "startup report: capability=%s attempts=%u last_error=%d helper_calls=%u first=%d second=%d recovery=%u\n",
		 report.capability_supported ? "supported" : "unsupported",
		 report.capability_attempts, report.capability_last_error,
		 report.helper_invocations, report.helper_results[0],
		 report.helper_results[1], report.recovery_path_used);
	for (i = 0; i < report.gpio_readback_count; i++)
		dev_info(&context->intf->dev,
			 "startup GPIO readback[%u]=%02x\n",
			 i, report.gpio_readbacks[i]);

	if (ret) {
		dev_err(&context->intf->dev,
			"asynchronous UB320-i startup failed: %d\n", ret);
		return;
	}

	mutex_lock(&context->state_lock);
	context->issue_opaque_12 = !report.capability_supported;
	context->startup_complete = true;
	mutex_unlock(&context->state_lock);

	dev_info(&context->intf->dev,
		 "UB320-i captured GPIO/capability/secondary-helper segment completed asynchronously; later bridge and stream initialization is not run\n");
}

/*
 * The vendor BDA driver reads register 2 first to distinguish ASV5211
 * device variants. The captured UB320-i returns status 0x01 and data 0x11,
 * 0x52. Keep this as a single read-only transaction; no GPIO or write
 * operation is attempted in this stage.
 *
 * The request builder is shared with host-side serialization tests. Using
 * kmalloc memory is required because usb_control_msg() needs a DMA-capable
 * data buffer; a stack array is not a suitable general USB transfer buffer.
 */
static int ub320i_read_chip_id(struct usb_interface *intf,
			       struct usb_device *udev,
			       u8 *device_type)
{
	struct ub320i_control_request request;
	u8 *response;
	int ret;

	/* Preserves the captured 0x17 / value=2 / index=0 / length=3 request. */
	ub320i_build_register_read_request(&request, UB320I_REGISTER_CHIP_ID, 2);
	response = kmalloc(request.length, GFP_KERNEL);
	if (!response) {
		dev_err(&intf->dev, "allocating chip-ID response buffer failed\n");
		return -ENOMEM;
	}

	ret = usb_control_msg(udev, usb_rcvctrlpipe(udev, 0),
			      request.request,
			      USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE,
			      request.value, request.index,
			      response, request.length, UB320I_REGISTER_TIMEOUT);
	if (ret < 0) {
		dev_err(&intf->dev, "chip-ID register read failed: %d\n", ret);
		goto out;
	}
	if (ret != request.length) {
		dev_err(&intf->dev,
			"short chip-ID response: expected %u bytes, got %d\n",
			request.length, ret);
		ret = -EREMOTEIO;
		goto out;
	}

	dev_info(&intf->dev,
		 "register 0x%02x response: status=%02x, id=%02x%02x\n",
		 UB320I_REGISTER_CHIP_ID, response[0], response[1], response[2]);

	ret = ub320i_parse_chip_id_response(response, request.length,
					   device_type);
	if (ret == -EREMOTEIO) {
		dev_err(&intf->dev,
			"chip-ID response has invalid status byte %02x\n",
			response[0]);
		goto out;
	}
	if (ret == -ENODEV) {
		dev_err(&intf->dev,
			"unrecognized chip-ID response %02x %02x\n",
			response[1], response[2]);
		goto out;
	}
	if (ret)
		goto out;

	dev_info(&intf->dev, "ASV5211 device type 0x%02x detected\n",
		 *device_type);

out:
	kfree(response);
	return ret;
}

static int ub320i_read_device_config(
				     struct usb_interface *intf,
				     struct usb_device *udev,
				     u8 config_out[
					     UB320I_CRYPTO_DEVICE_CONFIG_SIZE])
{
	const struct ub320i_transport_io io = {
		.context = udev,
		.control_in = ub320i_usb_control_in,
		.delay_ms = ub320i_usb_delay_ms,
	};
	u8 config[UB320I_DEVICE_CONFIG_SIZE] = { 0 };
	u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE] = { 0 };
	int ret;

	if (!config_out)
		return -EINVAL;
	memzero_explicit(config_out, UB320I_CRYPTO_DEVICE_CONFIG_SIZE);

	ret = ub320i_transport_read_device_config(&io, config);
	if (!ret)
		ret = ub320i_crypto_build_device_info_from_config(config,
							  device_info);
	if (!ret) {
		/*
		 * Hand the validated response to the caller. Without this copy the
		 * caller caches the zeroed output buffer as "valid" configuration,
		 * and session derivation later fails on the status byte.
		 */
		memcpy(config_out, config, UB320I_CRYPTO_DEVICE_CONFIG_SIZE);
		dev_info(&intf->dev,
			 "read-only EEPROM identity validated (magic and warm VID/PID match)\n");
	} else
		dev_warn(&intf->dev,
			 "read-only EEPROM identity check failed: %d\n", ret);

	/* Do not retain or print EEPROM-derived identity/crypto material. */
	memzero_explicit(device_info, sizeof(device_info));
	memzero_explicit(config, sizeof(config));
	if (ret)
		memzero_explicit(config_out, UB320I_CRYPTO_DEVICE_CONFIG_SIZE);
	return ret;
}


/*
 * Read-only reproduction of the vendor capability check at VA 0x1A648.
 * A complete response with status other than 0x01 is a protocol-level
 * unsupported result, not a USB transfer error. The captured UB320-i returns
 * 00 11. Retrying that response ten times matches the vendor's loop while
 * keeping this diagnostic entirely separate from startup writes.
 */
static void ub320i_readonly_capability_probe(struct usb_interface *intf,
					     struct usb_device *udev)
{
	struct ub320i_control_request request;
	u8 response[2] = { 0 };
	u8 last_status = 0;
	u8 last_value = 0;
	bool have_response = false;
	unsigned int attempt;
	int ret = -EREMOTEIO;

	ub320i_build_i2c_read_request(&request,
				     UB320I_STARTUP_CAPABILITY_ADDRESS,
				     UB320I_STARTUP_CAPABILITY_REGISTER, 0, 1);

	for (attempt = 0; attempt < UB320I_RETRY_MAX_ATTEMPTS; attempt++) {
		ret = ub320i_usb_control_in(udev, &request, response,
					    sizeof(response));
		if (ret == (int)sizeof(response)) {
			have_response = true;
			last_status = response[0];
			last_value = response[1];
			if (last_status == UB320I_I2C_STATUS_OK) {
				dev_info(&intf->dev,
					 "read-only capability probe: supported (status=%02x value=%02x attempts=%u)\n",
					 last_status, last_value, attempt + 1u);
				return;
			}
			ret = -EREMOTEIO;
		} else if (ret >= 0) {
			ret = -EREMOTEIO;
		}
		if (attempt + 1u < UB320I_RETRY_MAX_ATTEMPTS)
			msleep(UB320I_RETRY_DELAY_MS);
	}

	if (have_response)
		dev_info(&intf->dev,
			 "read-only capability probe: unsupported status=%02x value=%02x attempts=%u (complete USB responses)\n",
			 last_status, last_value, UB320I_RETRY_MAX_ATTEMPTS);
	else
		dev_warn(&intf->dev,
			 "read-only capability probe: no complete response after %u attempts (last error=%d)\n",
			 UB320I_RETRY_MAX_ATTEMPTS, ret);
}

static int ub320i_fw_probe(struct usb_interface *intf,
			   const struct usb_device_id *id)
{
	struct usb_device *udev = interface_to_usbdev(intf);
	int ret;

	if (id->idVendor == UB320I_WARM_VENDOR_ID &&
	    id->idProduct == UB320I_WARM_PRODUCT) {
		dev_info(&intf->dev, "UB320-i warm device detected\n");

		{
			struct ub320i_fw_context *context;

			dev_info(&intf->dev,
				 "scheduling warm-device identification and optional initialization on a dedicated worker\n");
			context = devm_kzalloc(&intf->dev, sizeof(*context),
					       GFP_KERNEL);
			if (!context)
				return -ENOMEM;

			context->intf = intf;
			mutex_init(&context->state_lock);
			context->udev = usb_get_dev(udev);
			context->transport.context = context->udev;
			context->transport.control_in = ub320i_usb_control_in;
			context->transport.delay_ms = ub320i_usb_delay_ms;
			context->run_readonly_config_probe =
				ub320i_enable_readonly_config_probe;
			context->run_readonly_capability_probe =
				ub320i_enable_readonly_capability_probe;
			context->run_startup = ub320i_enable_startup;
			context->workqueue = alloc_workqueue("ub320i_io",
							     WQ_UNBOUND |
							     WQ_MEM_RECLAIM,
							     1);
			if (!context->workqueue) {
				usb_put_dev(context->udev);
				return -ENOMEM;
			}

			INIT_WORK(&context->firmware_work, ub320i_firmware_work);
			INIT_WORK(&context->warm_work, ub320i_warm_work);
			usb_set_intfdata(intf, context);
			if (!queue_work(context->workqueue,
					&context->warm_work)) {
				usb_set_intfdata(intf, NULL);
				destroy_workqueue(context->workqueue);
				usb_put_dev(context->udev);
				return -EBUSY;
			}
			ret = device_create_file(&intf->dev, &dev_attr_ap_key);
			if (ret) {
				cancel_work_sync(&context->warm_work);
				usb_set_intfdata(intf, NULL);
				destroy_workqueue(context->workqueue);
				usb_put_dev(context->udev);
				return ret;
			}
			context->ap_key_attr_created = true;
			ret = device_create_file(&intf->dev, &dev_attr_state);
			if (ret) {
				device_remove_file(&intf->dev, &dev_attr_ap_key);
				context->ap_key_attr_created = false;
				cancel_work_sync(&context->warm_work);
				usb_set_intfdata(intf, NULL);
				destroy_workqueue(context->workqueue);
				usb_put_dev(context->udev);
				return ret;
			}
			context->state_attr_created = true;
			ret = device_create_file(&intf->dev, &dev_attr_session);
			if (ret) {
				device_remove_file(&intf->dev, &dev_attr_state);
				context->state_attr_created = false;
				device_remove_file(&intf->dev, &dev_attr_ap_key);
				context->ap_key_attr_created = false;
				cancel_work_sync(&context->warm_work);
				usb_set_intfdata(intf, NULL);
				destroy_workqueue(context->workqueue);
				usb_put_dev(context->udev);
				return ret;
			}
			context->session_attr_created = true;
			ret = device_create_file(&intf->dev, &dev_attr_dvb_control);
			if (ret) {
				device_remove_file(&intf->dev, &dev_attr_session);
				context->session_attr_created = false;
				device_remove_file(&intf->dev, &dev_attr_state);
				context->state_attr_created = false;
				device_remove_file(&intf->dev, &dev_attr_ap_key);
				context->ap_key_attr_created = false;
				cancel_work_sync(&context->warm_work);
				usb_set_intfdata(intf, NULL);
				destroy_workqueue(context->workqueue);
				usb_put_dev(context->udev);
				return ret;
			}
			context->dvb_attr_created = true;
			/* Diagnostics only: failure to create it is not fatal. */
			if (device_create_file(&intf->dev, &dev_attr_stream_stats))
				dev_warn(&intf->dev,
					 "stream_stats control was not created\n");
			else
				context->stats_attr_created = true;
			if (ub320i_enable_debug_tune) {
				/* Diagnostic only: failure to create it is not fatal. */
				if (device_create_file(&intf->dev, &dev_attr_tune))
					dev_warn(&intf->dev,
						 "debug tune control was not created\n");
				else
					context->tune_attr_created = true;
			}
		}
		return 0;
	}

	{
		struct ub320i_fw_context *context;

		dev_info(&intf->dev,
			 "UB320-i cold bootloader detected; scheduling firmware upload\n");
		context = devm_kzalloc(&intf->dev, sizeof(*context), GFP_KERNEL);
		if (!context)
			return -ENOMEM;

		context->intf = intf;
		mutex_init(&context->state_lock);
		context->udev = usb_get_dev(udev);
		context->firmware_status = -EINPROGRESS;
		context->workqueue = alloc_workqueue("ub320i_io",
						     WQ_UNBOUND | WQ_MEM_RECLAIM,
						     1);
		if (!context->workqueue) {
			usb_put_dev(context->udev);
			return -ENOMEM;
		}
		INIT_WORK(&context->firmware_work, ub320i_firmware_work);
		INIT_WORK(&context->warm_work, ub320i_warm_work);
		usb_set_intfdata(intf, context);
		if (!queue_work(context->workqueue, &context->firmware_work)) {
			usb_set_intfdata(intf, NULL);
			destroy_workqueue(context->workqueue);
			usb_put_dev(context->udev);
			return -EBUSY;
		}

		ret = device_create_file(&intf->dev, &dev_attr_firmware_status);
		if (ret) {
			cancel_work_sync(&context->firmware_work);
			usb_set_intfdata(intf, NULL);
			destroy_workqueue(context->workqueue);
			usb_put_dev(context->udev);
			return ret;
		}
		context->firmware_status_attr_created = true;
		ret = device_create_file(&intf->dev, &dev_attr_firmware_retry);
		if (ret) {
			device_remove_file(&intf->dev, &dev_attr_firmware_status);
			context->firmware_status_attr_created = false;
			cancel_work_sync(&context->firmware_work);
			usb_set_intfdata(intf, NULL);
			destroy_workqueue(context->workqueue);
			usb_put_dev(context->udev);
			return ret;
		}
		context->firmware_retry_attr_created = true;
	}
	return 0;
}

static const struct usb_device_id ub320i_fw_id_table[] = {
	{ USB_DEVICE(UB320I_VENDOR_ID, UB320I_BOOTLOADER_PRODUCT) },
	{ USB_DEVICE(UB320I_WARM_VENDOR_ID, UB320I_WARM_PRODUCT) },
	{ }
};
MODULE_DEVICE_TABLE(usb, ub320i_fw_id_table);

/*
 * usbcore invokes disconnect() for every successfully bound interface.
 * The cold firmware and warm startup workers use devm-owned context plus an
 * explicit USB-device reference. If experimental DVB was registered, stop
 * frontend polling and quiesce host URBs before releasing that context.
 */
static void ub320i_fw_disconnect(struct usb_interface *intf)
{
	struct ub320i_fw_context *context = usb_get_intfdata(intf);

	if (context && context->firmware_retry_attr_created) {
		device_remove_file(&intf->dev, &dev_attr_firmware_retry);
		context->firmware_retry_attr_created = false;
	}
	if (context && context->firmware_status_attr_created) {
		device_remove_file(&intf->dev, &dev_attr_firmware_status);
		context->firmware_status_attr_created = false;
	}
	if (context && context->stats_attr_created) {
		device_remove_file(&intf->dev, &dev_attr_stream_stats);
		context->stats_attr_created = false;
	}
	if (context && context->tune_attr_created) {
		/* Removal drains any in-flight tune store before teardown. */
		device_remove_file(&intf->dev, &dev_attr_tune);
		context->tune_attr_created = false;
	}
	if (context && context->dvb_attr_created) {
		device_remove_file(&intf->dev, &dev_attr_dvb_control);
		context->dvb_attr_created = false;
	}
	if (context && context->dvb_registered) {
		int ret;

		mutex_lock(&context->state_lock);
		ret = ub320i_dvb_core_unregister_disconnected(
				&context->dvb_core);
		if (!ret)
			context->dvb_registered = false;
		mutex_unlock(&context->state_lock);
		if (ret)
			dev_err(&intf->dev,
				"managed DVB disconnect teardown failed: %d\n",
				ret);
	}
	if (context && context->session_attr_created) {
		device_remove_file(&intf->dev, &dev_attr_session);
		context->session_attr_created = false;
	}
	if (context && context->state_attr_created) {
		device_remove_file(&intf->dev, &dev_attr_state);
		context->state_attr_created = false;
	}
	if (context && context->ap_key_attr_created) {
		/* Remove and drain sysfs stores before dropping their context. */
		device_remove_file(&intf->dev, &dev_attr_ap_key);
		context->ap_key_attr_created = false;
	}
	usb_set_intfdata(intf, NULL);
	if (context) {
		struct key *key;

		/*
		 * Wait for an in-flight request_firmware()/USB transfer before
		 * devm releases the context or the USB-device reference.
		 */
		cancel_work_sync(&context->firmware_work);
		cancel_work_sync(&context->warm_work);
		destroy_workqueue(context->workqueue);

		mutex_lock(&context->state_lock);
		key = context->ap_key_ref;
		context->ap_key_ref = NULL;
		mutex_unlock(&context->state_lock);
		if (key)
			key_put(key);
		memzero_explicit(context->device_config,
				 sizeof(context->device_config));
		context->device_config_valid = false;
		ub320i_crypto_session_destroy(&context->session);
		context->session_valid = false;

		usb_put_dev(context->udev);
	}
	dev_dbg(&intf->dev, "UB320-i USB interface disconnected\n");
}

static struct usb_driver ub320i_fw_driver = {
	.name = "ub320i_fw",
	.probe = ub320i_fw_probe,
	.disconnect = ub320i_fw_disconnect,
	.id_table = ub320i_fw_id_table,
};
module_usb_driver(ub320i_fw_driver);

MODULE_AUTHOR("masterlog80 / UB320-i Linux driver research");
MODULE_DESCRIPTION("KWorld UB320-i USB/DVB driver with gated experimental stream support");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(UB320I_FIRMWARE_NAME);
