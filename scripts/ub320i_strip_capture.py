#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Keep only the tuner's packets in a USBPcap capture; run this BEFORE sharing one.

  ub320i_strip_capture.py raw.pcapng clean.pcapng 7 8    # tuner's USB addresses

A root-hub capture also records keyboards, mice and storage on the same bus.
Also drops host metadata (OS, CPU) and packet options. The first packet is kept
so that timestamps relative to the start of the capture stay the same.
"""
import struct
import sys

SHB, IDB, EPB = 0x0A0D0D0A, 1, 6


def block(kind, body):
    size = len(body) + 12
    return struct.pack("<II", kind, size) + body + struct.pack("<I", size)


def strip(data, addresses):
    out, off, first = bytearray(), 0, True
    while off + 12 <= len(data):
        kind, size = struct.unpack_from("<II", data, off)
        if size < 12:
            raise ValueError("damaged or big-endian capture")
        body = data[off + 8:off + size - 4]
        off += size
        if kind == SHB:
            out += block(kind, body[:8] + b"\xff" * 8)
        elif kind == IDB:                       # keep only if_tsresol
            o, keep = 8, b""
            while o + 4 <= len(body):
                code, length = struct.unpack_from("<HH", body, o)
                if not code:
                    break
                step = 4 + ((length + 3) & ~3)
                if code == 9:
                    keep = body[o:o + step] + b"\0" * 4
                o += step
            out += block(kind, body[:8] + keep)
        elif kind == EPB:
            captured = struct.unpack_from("<I", body, 12)[0]
            # device address is at offset 19 of the USBPcap header
            if first or struct.unpack_from("<H", body, 20 + 19)[0] in addresses:
                out += block(kind, body[:20 + ((captured + 3) & ~3)])
            first = False
    return bytes(out)


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as src:
        clean = strip(src.read(), {int(a) for a in sys.argv[3:]})
    with open(sys.argv[2], "xb") as dst:
        dst.write(clean)
