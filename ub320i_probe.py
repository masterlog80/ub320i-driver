#!/usr/bin/env python3
"""Read-only USB descriptor probe for the KWorld UB320-i.

This tool only enumerates USB descriptors. It never claims or detaches an
interface and never sends vendor control requests, writes, or bulk reads.
"""

import argparse
import json
import sys

try:
    import usb.core
except ImportError:
    print("PyUSB is required: python3 -m pip install pyusb", file=sys.stderr)
    raise SystemExit(1)


DEVICE_IDS = {
    (0x1738, 0x5211): "bootloader",
    (0x1B80, 0xB320): "firmware-loaded",
}

TRANSFER_TYPES = {
    0: "control",
    1: "isochronous",
    2: "bulk",
    3: "interrupt",
}


def describe_device(device):
    configurations = []
    for config in device:
        interfaces = []
        for interface in config:
            endpoints = []
            for endpoint in interface:
                address = int(endpoint.bEndpointAddress)
                endpoints.append(
                    {
                        "address": f"0x{address:02X}",
                        "direction": "IN" if address & 0x80 else "OUT",
                        "transfer_type": TRANSFER_TYPES[int(endpoint.bmAttributes) & 0x03],
                        "max_packet_size": int(endpoint.wMaxPacketSize),
                        "interval": int(endpoint.bInterval),
                    }
                )
            interfaces.append(
                {
                    "number": int(interface.bInterfaceNumber),
                    "alternate_setting": int(interface.bAlternateSetting),
                    "class": int(interface.bInterfaceClass),
                    "subclass": int(interface.bInterfaceSubClass),
                    "protocol": int(interface.bInterfaceProtocol),
                    "endpoints": endpoints,
                }
            )
        configurations.append(
            {
                "value": int(config.bConfigurationValue),
                "interfaces": interfaces,
            }
        )

    vid = int(device.idVendor)
    pid = int(device.idProduct)
    return {
        "state": DEVICE_IDS[(vid, pid)],
        "vendor_id": f"0x{vid:04X}",
        "product_id": f"0x{pid:04X}",
        "bus": getattr(device, "bus", None),
        "address": getattr(device, "address", None),
        "device_class": int(device.bDeviceClass),
        "device_subclass": int(device.bDeviceSubClass),
        "device_protocol": int(device.bDeviceProtocol),
        "configurations": configurations,
    }


def print_text(item):
    print(
        f"{item['vendor_id']}:{item['product_id']} "
        f"({item['state']}) bus={item['bus']} address={item['address']}"
    )
    for config in item["configurations"]:
        print(f"  Configuration {config['value']}")
        for interface in config["interfaces"]:
            print(
                f"    Interface {interface['number']} "
                f"alt={interface['alternate_setting']} "
                f"class={interface['class']:02X}/"
                f"{interface['subclass']:02X}/{interface['protocol']:02X}"
            )
            for endpoint in interface["endpoints"]:
                print(
                    f"      {endpoint['address']} {endpoint['direction']:3s} "
                    f"{endpoint['transfer_type']:11s} "
                    f"max-packet={endpoint['max_packet_size']} "
                    f"interval={endpoint['interval']}"
                )


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--json",
        action="store_true",
        help="print descriptor information as JSON",
    )
    args = parser.parse_args(argv)

    try:
        devices = usb.core.find(find_all=True)
        matches = [
            describe_device(device)
            for device in (devices or [])
            if (int(device.idVendor), int(device.idProduct)) in DEVICE_IDS
        ]
    except usb.core.USBError as exc:
        print(f"USB enumeration failed: {exc}", file=sys.stderr)
        return 1

    if not matches:
        print("No UB320-i bootloader or firmware-loaded device found.", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(matches, indent=2))
    else:
        for index, item in enumerate(matches):
            if index:
                print()
            print_text(item)
        print()
        print("Read-only descriptor query completed; no interface was claimed and no commands were sent.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
