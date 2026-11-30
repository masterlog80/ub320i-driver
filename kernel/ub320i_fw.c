// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * KWorld UB320-i / AsicEN ASV5211: verified cold-boot firmware loader.
 *
 * This implements the captured cold-device firmware upload and a read-only
 * warm-device chip-ID request. The reconstructed GPIO/capability/secondary-
 * helper startup segment is strictly opt-in via enable_startup=false by
 * default. No DVB frontend is registered.
 */
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/usb.h>

#include "ub320i_protocol.h"
#include "ub320i_transport.h"
#include "ub320i_startup.h"
#include "ub320i_bridge.h"
#include "ub320i_tuner.h"
#include "ub320i_frontend_status.h"
#include "ub320i_stream_runtime.h"
#include "ub320i_stream_mode.h"
#include "ub320i_dvb_frontend.h"
#include "ub320i_dvb_core.h"
#include "ub320i_stream_queue.h"
#include "ub320i_bulk_urb.h"
#include "ub320i_bulk_pipeline.h"
#include "ub320i_crypto_session.h"
#include "ub320i_crypto_session_transport.h"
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

#define UB320I_VENDOR_ID          0x1738
#define UB320I_BOOTLOADER_PRODUCT 0x5211
#define UB320I_WARM_VENDOR_ID     0x1b80
#define UB320I_WARM_PRODUCT       0xb320

#define UB320I_REGISTER_CHIP_ID   0x02
#define UB320I_REGISTER_TIMEOUT   1000

#define UB320I_FIRMWARE_NAME      "ub320i.fw"
#define UB320I_FIRMWARE_SIZE      0x4000
#define UB320I_FIRMWARE_WINDEX    0x55dc
#define UB320I_CONTROL_TIMEOUT   5000

/*
 * Startup GPIO/I2C operations are opt-in and remain off for normal binding.
 * Enable only for a deliberate, reviewed hardware bring-up.
 */
static bool ub320i_enable_startup;
module_param_named(enable_startup, ub320i_enable_startup, bool, 0444);
MODULE_PARM_DESC(enable_startup,
		 "Enable captured UB320-i GPIO/I2C startup sequence on the warm device (default: false)");

struct ub320i_fw_segment {
	u8 request;
	u16 offset;
	u16 length;
};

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
 * Exact segments recovered from the vendor AS11Loader.sys disassembly and
 * confirmed by successful OUT completions in the 2026-11-29 USBPcap capture.
 * The gaps in the 16 KiB image are intentional: only 10 KiB are transferred.
 */
static const struct ub320i_fw_segment ub320i_fw_segments[] = {
	{ .request = 0xab, .offset = 0x0000, .length = 0x0c00 },
	{ .request = 0xab, .offset = 0x2000, .length = 0x0400 },
	{ .request = 0xab, .offset = 0x2800, .length = 0x1000 },
	{ .request = 0xac, .offset = 0x3800, .length = 0x0800 },
};

/*
 * usb_control_msg() requires a DMA-capable data buffer. request_firmware()
 * does not promise that fw->data is DMA-capable; for this image it can be
 * vmalloc-backed. Copy each (at most 4 KiB) segment into kmalloc memory
 * before submitting it to the USB host controller.
 */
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

	for (i = 0; i < ARRAY_SIZE(ub320i_fw_segments); i++) {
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

	if (response[1] == 0x11 && response[2] == 0x52) {
		if (device_type)
			*device_type = 0x11;
		dev_info(&intf->dev,
			 "ASV5211 device type 0x11 detected\n");
		ret = 0;
		goto out;
	}
	if (response[1] == 0x16 && response[2] == 0x52) {
		if (device_type)
			*device_type = 0x16;
		dev_info(&intf->dev,
			 "ASV5211 device type 0x16 detected\n");
		ret = 0;
		goto out;
	}

	dev_err(&intf->dev,
		"unrecognized chip-ID response %02x %02x\n",
		response[1], response[2]);
	ret = -ENODEV;

out:
	kfree(response);
	return ret;
}

static int ub320i_fw_probe(struct usb_interface *intf,
			   const struct usb_device_id *id)
{
	struct usb_device *udev = interface_to_usbdev(intf);
	const struct firmware *fw;
	int ret;

	if (id->idVendor == UB320I_WARM_VENDOR_ID &&
	    id->idProduct == UB320I_WARM_PRODUCT) {
		struct ub320i_startup_report report;
		struct ub320i_transport_io io;
		unsigned int i;
		u8 device_type = 0;

		dev_info(&intf->dev, "UB320-i warm device detected\n");
		ret = ub320i_read_chip_id(intf, udev, &device_type);
		if (ret || !ub320i_enable_startup)
			return ret;

		io.context = udev;
		io.control_in = ub320i_usb_control_in;
		io.delay_ms = ub320i_usb_delay_ms;

		dev_warn(&intf->dev,
			 "explicit startup enable is active; sending captured GPIO/I2C initialization requests\n");
		ret = ub320i_transport_run_startup(&io, device_type, 0,
						   &report);
		dev_info(&intf->dev,
			 "startup report: capability=%s attempts=%u last_error=%d helper_calls=%u first=%d second=%d recovery=%u\n",
			 report.capability_supported ? "supported" : "unsupported",
			 report.capability_attempts, report.capability_last_error,
			 report.helper_invocations, report.helper_results[0],
			 report.helper_results[1], report.recovery_path_used);
		for (i = 0; i < report.gpio_readback_count; i++)
			dev_info(&intf->dev, "startup GPIO readback[%u]=%02x\n",
				 i, report.gpio_readbacks[i]);
		if (ret) {
			dev_err(&intf->dev, "UB320-i startup failed: %d\n", ret);
			return ret;
		}

		dev_info(&intf->dev,
			 "UB320-i captured GPIO/capability/secondary-helper segment completed; later bridge and stream initialization is not run\n");
		return 0;
	}

	dev_info(&intf->dev, "UB320-i cold bootloader detected\n");

	ret = request_firmware(&fw, UB320I_FIRMWARE_NAME, &intf->dev);
	if (ret) {
		dev_err(&intf->dev, "request_firmware(%s) failed: %d\n",
			UB320I_FIRMWARE_NAME, ret);
		return ret;
	}

	ret = ub320i_upload_firmware(udev, fw);
	release_firmware(fw);
	return ret;
}

static const struct usb_device_id ub320i_fw_id_table[] = {
	{ USB_DEVICE(UB320I_VENDOR_ID, UB320I_BOOTLOADER_PRODUCT) },
	{ USB_DEVICE(UB320I_WARM_VENDOR_ID, UB320I_WARM_PRODUCT) },
	{ }
};
MODULE_DEVICE_TABLE(usb, ub320i_fw_id_table);

/*
 * usbcore invokes disconnect() unconditionally when an interface that
 * successfully bound to this driver is removed. The firmware upload causes
 * the cold device to disconnect and re-enumerate, so even this early-stage
 * driver must provide the callback. There are no persistent URBs or
 * interface-private allocations to release at this stage.
 */
static void ub320i_fw_disconnect(struct usb_interface *intf)
{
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
MODULE_DESCRIPTION("KWorld UB320-i firmware loader and opt-in startup bring-up");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(UB320I_FIRMWARE_NAME);
