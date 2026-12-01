#!/usr/bin/env python3
"""List vendor control-request setup packets from the UB320-i USBPcap capture.

Offline and read-only: parses the PCAPNG, sends nothing to any device, and
prints only setup-packet fields (request code, wValue, wIndex, wLength) with
timestamps. It never prints data stages, so no payload bytes are shown.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

USBPCAP_HEADER_MIN = 27
TRANSFER_CONTROL = 2


def parse_control_setups(path: Path):
    """Return setup-stage submissions as dicts, in capture order.

    Times are seconds from the first control setup packet.
    """
    data = path.read_bytes()
    pos = 0
    tsres = 1e-6
    out = []
    while pos + 12 <= len(data):
        block_type, block_len = struct.unpack_from("<II", data, pos)
        if block_len < 12:
            break
        if block_type == 1:  # Interface Description Block
            opt = pos + 16
            while opt + 4 <= pos + block_len - 4:
                code, length = struct.unpack_from("<HH", data, opt)
                if code == 0:
                    break
                if code == 9 and length >= 1:  # if_tsresol
                    v = data[opt + 4]
                    tsres = 2.0 ** -(v & 0x7F) if v & 0x80 else 10.0 ** -v
                opt += 4 + ((length + 3) & ~3)
        elif block_type == 6:  # Enhanced Packet Block
            _iface, ts_hi, ts_lo, caplen, _orig = struct.unpack_from(
                "<IIIII", data, pos + 8)
            pkt = data[pos + 28:pos + 28 + caplen]
            if len(pkt) >= USBPCAP_HEADER_MIN:
                hdr_len, _irp, _status, _func, info, _bus, dev, _ep, xfer, _dl = (
                    struct.unpack_from("<HQIHBHHBBI", pkt, 0))
                if xfer == TRANSFER_CONTROL and hdr_len >= 28 and len(pkt) >= hdr_len + 8:
                    stage = pkt[27]
                    host_to_device_submit = (info & 1) == 0
                    if stage == 0 and host_to_device_submit:
                        bm, req, value, index, length = struct.unpack_from(
                            "<BBHHH", pkt, hdr_len)
                        out.append({
                            "t": ((ts_hi << 32) | ts_lo) * tsres,
                            "device": dev, "bm": bm, "request": req,
                            "value": value, "index": index, "length": length,
                        })
        pos += (block_len + 3) & ~3
    if out:
        t0 = out[0]["t"]
        for item in out:
            item["t"] -= t0
    return out


def run_lengths(items):
    runs = []
    for item in items:
        key = (item["bm"], item["request"])
        if runs and runs[-1]["key"] == key:
            runs[-1]["count"] += 1
            runs[-1]["end"] = item["t"]
        else:
            runs.append({"key": key, "count": 1,
                         "start": item["t"], "end": item["t"]})
    return runs


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pcapng", type=Path)
    parser.add_argument("--device", type=int, default=8,
                        help="USBPcap device address (default 8, the warm tuner)")
    parser.add_argument("--start", type=float, default=0.0)
    parser.add_argument("--end", type=float, default=float("inf"))
    args = parser.parse_args()

    items = [i for i in parse_control_setups(args.pcapng)
             if i["device"] == args.device and args.start <= i["t"] <= args.end]
    for run in run_lengths(items):
        bm, req = run["key"]
        print(f"{run['start']:9.3f}-{run['end']:9.3f}s x{run['count']:<3d} "
              f"bm=0x{bm:02x} req=0x{req:02x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
