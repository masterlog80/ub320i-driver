#!/usr/bin/env python3
"""Unit tests for the passive UB320-i USB enumeration observer."""

import importlib.util
import sys
from pathlib import Path
import unittest

MODULE_PATH = Path(__file__).resolve().parents[1] / "scripts" / "observe-ub320i-enumeration.py"
SPEC = importlib.util.spec_from_file_location("ub320i_observer", MODULE_PATH)
observer = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = observer
SPEC.loader.exec_module(observer)


class ParseLsusbTests(unittest.TestCase):
    def test_parses_cold_and_warm_ids(self):
        output = """Bus 002 Device 004: ID 1738:5211 Afatech
Bus 002 Device 005: ID 1b80:b320 Afatech ISDB-T UB320-i
"""
        devices = observer.parse_lsusb(output)
        self.assertEqual(
            devices,
            [
                observer.UsbDevice("002", "004", "1738:5211"),
                observer.UsbDevice("002", "005", "1b80:b320"),
            ],
        )

    def test_ignores_unrelated_and_malformed_lines(self):
        output = """Bus 001 Device 001: ID 1d6b:0002 Linux Foundation
not an lsusb line
"""
        self.assertEqual(len(observer.parse_lsusb(output)), 1)
        self.assertEqual(
            observer.parse_lsusb(output)[0].vendor_product, "1d6b:0002"
        )

    def test_does_not_confuse_warm_device_on_another_bus(self):
        devices = observer.parse_lsusb(
            "Bus 003 Device 002: ID 1b80:b320 Afatech\n"
        )
        self.assertEqual(devices[0].bus, "003")
        self.assertNotEqual(devices[0].bus, "002")


if __name__ == "__main__":
    unittest.main()
