#!/usr/bin/env python3
"""Passively observe UB320-i cold-to-warm USB re-enumeration.

This tool only polls `lsusb`. It does not load/unload modules, reset or
unbind USB devices, issue control/bulk requests, or change module parameters.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import time
from dataclasses import dataclass

COLD_ID = "1738:5211"
WARM_ID = "1b80:b320"
USB_LINE = re.compile(
    r"^Bus\s+(\d+)\s+Device\s+(\d+):\s+ID\s+([0-9a-fA-F]{4}:[0-9a-fA-F]{4})\b"
)


@dataclass(frozen=True)
class UsbDevice:
    bus: str
    device: str
    vendor_product: str


def parse_lsusb(output: str) -> list[UsbDevice]:
    """Parse standard lsusb lines; ignore unrelated or unparseable output."""
    devices = []
    for line in output.splitlines():
        match = USB_LINE.match(line.strip())
        if match:
            devices.append(
                UsbDevice(
                    bus=match.group(1),
                    device=match.group(2),
                    vendor_product=match.group(3).lower(),
                )
            )
    return devices


def snapshot() -> list[UsbDevice]:
    result = subprocess.run(
        ["lsusb"], check=True, capture_output=True, text=True
    )
    return parse_lsusb(result.stdout)


def observe(timeout: float, interval: float) -> int:
    start = time.monotonic()
    deadline = start + timeout
    cold_bus: str | None = None

    print("UB320-i passive USB enumeration observer")
    print(f"Waiting for cold ID {COLD_ID}; timeout={timeout:g}s")
    print("No USB requests or device state changes will be performed.")

    while time.monotonic() < deadline:
        try:
            devices = snapshot()
        except FileNotFoundError:
            print("ERROR: lsusb not found (install the usbutils package).", file=sys.stderr)
            return 2
        except subprocess.CalledProcessError as exc:
            print(f"ERROR: lsusb failed: {exc}", file=sys.stderr)
            return 2

        cold = [d for d in devices if d.vendor_product == COLD_ID]
        if cold_bus is None and cold:
            cold_bus = cold[0].bus
            print(
                f"[{time.monotonic() - start:6.1f}s] Cold device detected "
                f"on USB bus {cold_bus}, device {cold[0].device}."
            )
            print(f"Now waiting for warm ID {WARM_ID} on the same USB bus.")

        if cold_bus is not None:
            warm = [
                d for d in devices
                if d.vendor_product == WARM_ID and d.bus == cold_bus
            ]
            cold_still_present = any(d.bus == cold_bus for d in cold)
            if warm and not cold_still_present:
                print(
                    f"[{time.monotonic() - start:6.1f}s] PASS: warm device "
                    f"detected on USB bus {cold_bus}, device {warm[0].device}."
                )
                print("Cold-to-warm USB re-enumeration was observed.")
                print("This does not validate tuner initialization, streaming, or TV reception.")
                return 0

        time.sleep(min(interval, max(0.0, deadline - time.monotonic())))

    if cold_bus is None:
        print(
            f"TIMEOUT: cold ID {COLD_ID} was not observed. "
            "Connect or power-cycle the tuner, then run this observer again.",
            file=sys.stderr,
        )
    else:
        print(
            f"TIMEOUT: cold ID {COLD_ID} was seen on bus {cold_bus}, "
            f"but a subsequent warm ID {WARM_ID} was not observed on that bus.",
            file=sys.stderr,
        )
    return 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--timeout", type=float, default=120.0,
        help="maximum observation time in seconds (default: 120)",
    )
    parser.add_argument(
        "--interval", type=float, default=0.5,
        help="poll interval in seconds (default: 0.5)",
    )
    args = parser.parse_args()
    if args.timeout <= 0 or args.interval <= 0:
        parser.error("--timeout and --interval must be positive")
    return observe(args.timeout, args.interval)


if __name__ == "__main__":
    raise SystemExit(main())
