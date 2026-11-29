// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * KWorld UB320-i / AsicEN ASV5211: verified cold-boot firmware loader.
 *
 * This deliberately implements only the captured, verified firmware upload.
 * It does not issue any operational tuner, GPIO, I2C, bridge or stream
 * requests, and it does not claim to provide a DVB frontend yet.
 */
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/usb.h>

#define UB320I_VENDOR_ID          0x1738
#define UB320I_BOOTLOADER_PRODUCT 0x5211
#define UB320I_WARM_VENDOR_ID     0x1b80
#define UB320I_WARM_PRODUCT       0xb320

#define UB320I_FIRMWARE_NAME      "ub320i.fw"
#define UB320I_FIRMWARE_SIZE      0x4000
#define UB320I_FIRMWARE_WINDEX    0x55dc
#define UB320I_CONTROL_TIMEOUT   5000

struct ub320i_fw_segment {
	u8 request;
	u16 offset;
	u16 length;
};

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

		ret = usb_control_msg(udev, usb_sndctrlpipe(udev, 0),
				      seg->request,
				      USB_DIR_OUT | USB_TYPE_VENDOR |
					      USB_RECIP_DEVICE,
				      seg->offset, UB320I_FIRMWARE_WINDEX,
				      (void *)(fw->data + seg->offset),
				      seg->length, UB320I_CONTROL_TIMEOUT);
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

static int ub320i_fw_probe(struct usb_interface *intf,
			   const struct usb_device_id *id)
{
	struct usb_device *udev = interface_to_usbdev(intf);
	const struct firmware *fw;
	int ret;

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
	{ }
};
MODULE_DEVICE_TABLE(usb, ub320i_fw_id_table);

static struct usb_driver ub320i_fw_driver = {
	.name = "ub320i_fw",
	.probe = ub320i_fw_probe,
	.id_table = ub320i_fw_id_table,
};
module_usb_driver(ub320i_fw_driver);

MODULE_AUTHOR("masterlog80 / UB320-i Linux driver research");
MODULE_DESCRIPTION("KWorld UB320-i verified firmware loader (bring-up stage)");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(UB320I_FIRMWARE_NAME);
