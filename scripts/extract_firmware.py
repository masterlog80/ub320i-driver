#!/usr/bin/env python3
"""Recover the verified 16 KiB UB320-i firmware from vendor AS11Loader.sys.

Offline only: this tool reads a PE file and writes a firmware image. It does
not enumerate, open, or send commands to USB devices and never loads a driver.
Requires Python package 'cryptography'.
"""
from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

PAYLOAD_SIZE = 0x4000
AES128_KEY = bytes.fromhex("277883a707d748ed8e12abfb89ccbd77")
EXPECTED_SHA256 = "46d0b61554f436516445a8aafbc7114de434cc7d13a8bc964cb870d68c090967"
EXPECTED_ENCODED_PREFIX = bytes.fromhex("d3de96f7546845267f913207c655cb55")
# (PE Machine, payload file offset, adjacent wIndex file offset)
LAYOUTS = {
    0x8664: (0x72D0, 0x72C0, "x64"),
    0x014C: (0x55D8, 0x55D0, "x86"),
}
EXPECTED_WINDEX = 0x55DC


def inspect_pe(data: bytes):
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("input is not a PE image (missing MZ header)")
    peoff = struct.unpack_from("<I", data, 0x3C)[0]
    if peoff + 24 > len(data) or data[peoff:peoff + 4] != b"PE\0\0":
        raise ValueError("invalid PE signature")
    machine, nsections = struct.unpack_from("<HH", data, peoff + 4)
    opt_size = struct.unpack_from("<H", data, peoff + 20)[0]
    opt = peoff + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    expected_magic = {0x8664: 0x20B, 0x014C: 0x10B}.get(machine)
    if expected_magic is None or magic != expected_magic:
        raise ValueError("expected the x86 or x64 vendor AS11Loader.sys PE image")
    table = opt + opt_size
    sections = []
    for i in range(nsections):
        off = table + i * 40
        name = data[off:off + 8].split(b"\0", 1)[0].decode("ascii", "replace")
        _, _, raw_size, raw_offset = struct.unpack_from("<IIII", data, off + 8)
        sections.append((name, raw_offset, raw_size))
    return machine, sections


def extract(driver: Path) -> tuple[bytes, str]:
    data = driver.read_bytes()
    machine, sections = inspect_pe(data)
    payload_offset, index_offset, arch = LAYOUTS[machine]
    data_section = next((s for s in sections if s[0] == ".data"), None)
    if data_section is None:
        raise ValueError("PE image has no .data section")
    _, raw, raw_size = data_section
    if not (raw <= payload_offset and payload_offset + PAYLOAD_SIZE <= raw + raw_size):
        raise ValueError("embedded payload range is not inside the .data section")
    if struct.unpack_from("<H", data, index_offset)[0] != EXPECTED_WINDEX:
        raise ValueError("expected adjacent USB wIndex marker 0x55DC not found")
    encoded = data[payload_offset:payload_offset + PAYLOAD_SIZE]
    if len(encoded) != PAYLOAD_SIZE or encoded[:16] != EXPECTED_ENCODED_PREFIX:
        raise ValueError("embedded firmware payload signature/length mismatch")

    # The loader subtracts one from each stored byte before AES-128 decryption.
    ciphertext = bytes((b - 1) & 0xFF for b in encoded)
    try:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    except ImportError as exc:
        raise RuntimeError(
            "missing dependency 'cryptography'; on Ubuntu install it with: "
            "sudo apt install python3-cryptography"
        ) from exc
    decryptor = Cipher(algorithms.AES(AES128_KEY), modes.ECB()).decryptor()
    firmware = decryptor.update(ciphertext) + decryptor.finalize()
    digest = hashlib.sha256(firmware).hexdigest()
    if len(firmware) != PAYLOAD_SIZE or digest != EXPECTED_SHA256:
        raise ValueError(
            f"recovered image failed SHA-256 verification: size={len(firmware)}, sha256={digest}"
        )
    return firmware, arch


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path, help="x86 or x64 AS11Loader.sys from the vendor ZIP")
    parser.add_argument("-o", "--output", type=Path, default=Path("ub320i.fw"),
                        help="output firmware path (default: ./ub320i.fw)")
    args = parser.parse_args()
    try:
        firmware, arch = extract(args.driver)
        args.output.write_bytes(firmware)
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(f"Source architecture: {arch}")
    print(f"Wrote {len(firmware)} bytes to {args.output}")
    print(f"SHA-256: {hashlib.sha256(firmware).hexdigest()}")
    print("Verified against the known firmware image hash.")
    print("No USB device was accessed; no driver was loaded.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
