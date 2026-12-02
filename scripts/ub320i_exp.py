#!/usr/bin/env python3
"""Send named, capture-derived request sequences to the live UB320-i.

Purpose: while the kernel driver holds a stream open (for example
tools/ub320i_dvr_probe running in another terminal), try the Windows steps the
Linux lifecycle omits, one at a time, and watch the driver's stream_stats.

Every request below was copied from the committed Windows capture
(capture/ub320i-full-session.pcapng, warm device) and is checked against it
by tests/test_ub320i_exp.py. There is deliberately no free-form "send raw
request" mode. Control transfers use endpoint 0 and do not claim the interface,
so the kernel driver stays bound.

  ffff [N]   N x 0x13 wValue=0xFFFF (16 ms apart); the capture sends 3 right
             after the channel start and 2 at the end of each restart cycle
  reset      filter reset, channel 0 mode 1 (0x09)
  rd40       read bridge register 0x40 (0x04)
  runbit     write bridge register 0x40 = 0x0F (run bit set)
  cycle      the capture's restart cycle: read 0x40, filter reset, ~132 ms
             wait, write 0x40/0x41/0x43, then 2 x 0x13 0xFFFF

Usage: ub320i_exp.py [--dry-run] COMMAND [N]
Needs pyusb (apt install python3-usb) and root (or a udev rule).
"""
from __future__ import annotations

import argparse
import sys
import time
from typing import NamedTuple

VENDOR_IN = 0xC0
WARM_VID, WARM_PID = 0x1B80, 0xB320


class Req(NamedTuple):
    name: str
    request: int
    value: int
    index: int
    length: int


FFFF = Req("0x13 FFFF", 0x13, 0xFFFF, 0x0000, 1)
RESET = Req("filter reset ch0 mode1", 0x09, 0x0100, 0x0000, 1)
RD40 = Req("read reg 0x40", 0x04, 0x0040, 0x0000, 2)
WR40 = Req("write reg 0x40 = 0x0F", 0x05, 0x0F40, 0x0000, 2)
WR41 = Req("write reg 0x41 = 0x1FFF", 0x05, 0x1F41, 0x00FF, 3)
WR43 = Req("write reg 0x43 = 0x1FFF", 0x05, 0x1F43, 0x00FF, 3)

# Items are either a Req or a float (seconds to sleep).
CYCLE_DELAY = 0.132
FFFF_GAP = 0.016


def expand(command: str, count: int = 1):
    if command == "ffff":
        items: list = []
        for i in range(count):
            if i:
                items.append(FFFF_GAP)
            items.append(FFFF)
        return items
    if command == "reset":
        return [RESET]
    if command == "rd40":
        return [RD40]
    if command == "runbit":
        return [WR40]
    if command == "cycle":
        return [RD40, RESET, CYCLE_DELAY, WR40, WR41, WR43, FFFF,
                FFFF_GAP, FFFF]
    raise ValueError(f"unknown command {command!r}")


COMMANDS = ("ffff", "reset", "rd40", "runbit", "cycle")


def requests_only(items):
    return [i for i in items if isinstance(i, Req)]


def run(items, dry_run: bool) -> int:
    dev = None
    if not dry_run:
        import usb.core  # imported lazily so the tests need no pyusb

        dev = usb.core.find(idVendor=WARM_VID, idProduct=WARM_PID)
        if dev is None:
            print("warm UB320-i (1b80:b320) not found", file=sys.stderr)
            return 1
    for item in items:
        if isinstance(item, float):
            time.sleep(item)
            continue
        line = (f"{item.name}: bm=0x{VENDOR_IN:02x} req=0x{item.request:02x} "
                f"wValue=0x{item.value:04x} wIndex=0x{item.index:04x} "
                f"wLength={item.length}")
        if dry_run:
            print("[dry-run]", line)
            continue
        try:
            data = dev.ctrl_transfer(VENDOR_IN, item.request, item.value,
                                     item.index, item.length, timeout=2000)
        except Exception as exc:  # stop at the first failure, never retry
            print(f"{line}\n  FAILED: {exc}", file=sys.stderr)
            return 1
        print(f"{line}\n  -> {bytes(data).hex()}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("--dry-run", action="store_true",
                        help="print the requests without sending anything")
    parser.add_argument("command", choices=COMMANDS)
    parser.add_argument("count", nargs="?", type=int, default=1,
                        help="repeat count for ffff (1-8)")
    args = parser.parse_args()
    if not 1 <= args.count <= 8:
        parser.error("count must be 1-8")
    return run(expand(args.command, args.count), args.dry_run)


if __name__ == "__main__":
    sys.exit(main())
