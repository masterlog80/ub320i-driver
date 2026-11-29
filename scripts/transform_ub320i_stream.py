#!/usr/bin/env python3
"""Experimental offline mirror of the UB320-i x64 BDA packet transform.

Input must be a flat, concatenated bulk-IN payload from endpoint 0x81, not a
pcapng file. The tool locates eight 188-byte sync markers (0x47 or 0xC7).
Choose the path after inspecting the driver's bRequest=0x02 capability probe:

  aes       mirror the driver's AES path (normalize C7 sync, then AES transform)
  raw       mirror the driver's bypass path (leave bytes unchanged)
  normalize normalize C7 sync only (diagnostic comparison)

This is a research/validation tool; its output has not yet been checked against
the original USBPcap capture. It never accesses USB hardware.
Requires Python package 'cryptography' for --mode aes.
"""
from __future__ import annotations

import argparse
import hashlib
import sys
from pathlib import Path

PACKET_SIZE = 188
SYNC_BYTES = (0x47, 0xC7)
AES128_KEY = bytes.fromhex("ad1e56a4e8c14cce90f733927714f8b9")


def find_alignment(data: bytes) -> tuple[int, int]:
    """Return (offset, mode); mode 2 means the first three syncs are C7."""
    last = len(data) - 7 * PACKET_SIZE
    for offset in range(max(0, last)):
        syncs = [data[offset + i * PACKET_SIZE] for i in range(8)]
        if all(value in SYNC_BYTES for value in syncs):
            mode = 2 if syncs[0] == syncs[1] == syncs[2] == 0xC7 else 1
            return offset, mode
    raise ValueError("no run of eight 188-byte 0x47/0xC7 sync markers found")


def transform_packets(data: bytes, mode: str) -> tuple[bytes, int, int]:
    offset, sync_mode = find_alignment(data)
    aligned = bytearray(data[offset:])
    packet_count = len(aligned) // PACKET_SIZE
    if packet_count < 8:
        raise ValueError("aligned stream contains fewer than eight complete packets")
    usable = packet_count * PACKET_SIZE
    del aligned[usable:]

    cipher = None
    if mode == "aes":
        try:
            from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        except ImportError as exc:
            raise RuntimeError(
                "missing dependency 'cryptography'; on Ubuntu install it with: "
                "sudo apt install python3-cryptography"
            ) from exc
        cipher = Cipher(algorithms.AES(AES128_KEY), modes.ECB())

    for packet_start in range(0, usable, PACKET_SIZE):
        if mode in ("aes", "normalize") and sync_mode == 2:
            aligned[packet_start] &= 0x7F
        if mode == "aes":
            # Mirrors the vendor's 12 AES blocks: 16 bytes each, 15-byte stride.
            # In-place replacement preserves the one-byte overlap/feedback.
            for block_index in range(12):
                block_start = packet_start + 7 + block_index * 15
                block = bytes(aligned[block_start:block_start + 16])
                encryptor = cipher.encryptor()
                encrypted = encryptor.update(block) + encryptor.finalize()
                aligned[block_start:block_start + 16] = encrypted
    return bytes(aligned), offset, sync_mode


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="flat concatenated bulk-IN payload")
    parser.add_argument("-o", "--output", type=Path, required=True, help="output packet stream")
    parser.add_argument("--mode", choices=("aes", "raw", "normalize"), required=True,
                        help="transform path to mirror or compare")
    args = parser.parse_args()
    try:
        result, offset, sync_mode = transform_packets(args.input.read_bytes(), args.mode)
        args.output.write_bytes(result)
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(f"Alignment offset: {offset}")
    print(f"Vendor sync mode: {sync_mode} ({'C7/C7/C7' if sync_mode == 2 else '47 or mixed'})")
    print(f"Packets: {len(result) // PACKET_SIZE}")
    print(f"Transform mode: {args.mode}")
    print(f"Output: {args.output} ({len(result)} bytes)")
    print(f"SHA-256: {hashlib.sha256(result).hexdigest()}")
    print("Offline only; no USB device was accessed.")
    print("Research status: output still requires validation against the vendor capture.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
