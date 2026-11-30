#!/usr/bin/env python3
"""Unit tests for the offline UB320-i MPEG-TS validator."""
from __future__ import annotations

import pathlib
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.inspect_ub320i_ts import inspect_transport_stream, mpeg_crc32


def with_crc(section: bytes) -> bytes:
    return section + mpeg_crc32(section).to_bytes(4, "big")


def packet(pid: int, cc: int, payload: bytes, pusi: bool = False,
           sync: int = 0x47, afc: int = 1) -> bytes:
    header = bytes([
        sync,
        ((0x40 if pusi else 0) | ((pid >> 8) & 0x1F)),
        pid & 0xFF,
        ((afc & 3) << 4) | (cc & 0x0F),
    ])
    if afc != 1:
        raise ValueError("fixture helper currently builds payload-only packets")
    if len(payload) > 184:
        raise ValueError("payload too long")
    return header + payload + bytes([0xFF]) * (184 - len(payload))


def pat_section() -> bytes:
    # Program 1 is carried on PMT PID 0x0100.
    return with_crc(bytes([
        0x00, 0xB0, 0x0D, 0x00, 0x01, 0xC1, 0x00, 0x00,
        0x00, 0x01, 0xE1, 0x00,
    ]))


def pmt_section() -> bytes:
    # Program 1, PCR PID 0x0101, one H.264 elementary stream on PID 0x0101.
    return with_crc(bytes([
        0x02, 0xB0, 0x12, 0x00, 0x01, 0xC1, 0x00, 0x00,
        0xE1, 0x01, 0xF0, 0x00, 0x1B, 0xE1, 0x01, 0xF0, 0x00,
    ]))


class TransportStreamValidatorTests(unittest.TestCase):
    def test_crc_and_pat_pmt_pes(self):
        pat = pat_section()
        pmt = pmt_section()
        self.assertEqual(mpeg_crc32(pat), 0)
        self.assertEqual(mpeg_crc32(pmt), 0)

        data = b"".join([
            packet(0x0000, 0, b"\x00" + pat, pusi=True),
            packet(0x0100, 0, b"\x00" + pmt, pusi=True),
            packet(0x0101, 0, b"\x00\x00\x01\xE0\x00\x08\x80\x00\x00", pusi=True),
        ])
        result = inspect_transport_stream(data)
        self.assertEqual(result["packets"], 3)
        self.assertEqual(result["pat_sections"], 1)
        self.assertEqual(result["pat_programs"], {1: 0x0100})
        self.assertEqual(result["pmt_sections"][0x0100]["program"], 1)
        self.assertEqual(result["pmt_sections"][0x0100]["streams"], [(0x1B, 0x0101)])
        self.assertEqual(result["pes_start_packets"], {0x0101: 1})
        self.assertEqual(result["bad_psi_crc"], 0)
        self.assertEqual(result["adaptation_errors"], [])
        self.assertEqual(result["continuity_errors"], [])

    def test_vendor_sync_normalization_is_explicit(self):
        data = packet(0x0020, 0, b"payload", sync=0xC7)
        with self.assertRaisesRegex(ValueError, "invalid sync byte"):
            inspect_transport_stream(data)
        result = inspect_transport_stream(data, normalize_c7=True)
        self.assertEqual(result["packets"], 1)

    def test_continuity_gap_is_reported(self):
        data = b"".join([
            packet(0x0101, 0, b"first", pusi=True),
            packet(0x0101, 2, b"second"),
        ])
        result = inspect_transport_stream(data)
        self.assertEqual(len(result["continuity_errors"]), 1)
        self.assertEqual(result["continuity_errors"][0][1:], (0x0101, 0, 2, 1))

    def test_bad_psi_crc_is_reported(self):
        section = bytearray(pat_section())
        section[-1] ^= 0x01
        result = inspect_transport_stream(
            packet(0, 0, b"\x00" + bytes(section), pusi=True)
        )
        self.assertEqual(result["pat_sections"], 0)
        self.assertEqual(result["bad_psi_crc"], 1)

    def test_invalid_sync_and_partial_tail_rejected(self):
        with self.assertRaisesRegex(ValueError, "multiple of 188"):
            inspect_transport_stream(b"\x47")
        bad = bytearray(packet(0x20, 0, b"payload"))
        bad[0] = 0x00
        with self.assertRaisesRegex(ValueError, "invalid sync byte"):
            inspect_transport_stream(bytes(bad))


if __name__ == "__main__":
    unittest.main()
