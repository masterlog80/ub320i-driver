#!/usr/bin/env python3
"""Pin the request ordering observed in the committed Windows capture.

These are temporal facts about one captured session on the warm device (USBPcap
address 8). They show what the device saw; they are not a proof of a caller /
callee edge in the Windows driver.
"""
from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location(
    "list_ub320i_control_requests",
    ROOT / "scripts" / "list_ub320i_control_requests.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

WARM_DEVICE = 8
VENDOR_IN = 0xC0  # excludes standard (0x80) and class (0x21) requests that
                  # reuse the same bRequest numbers, e.g. GET_DESCRIPTOR=0x06
items = [i for i in module.parse_control_setups(
    ROOT / "capture" / "ub320i-full-session.pcapng")
    if i["device"] == WARM_DEVICE and i["bm"] == VENDOR_IN]
by_request = {}
for item in items:
    by_request.setdefault(item["request"], []).append(item)

r12 = by_request[0x12]
r13 = by_request[0x13]
r06 = by_request[0x06]
r0a = by_request[0x0A]

# Exactly two opaque-0x12 submissions, each immediately after a 0x0A.
assert len(r12) == 2
for call in r12:
    preceding = [i for i in items if i["t"] < call["t"]][-1]
    assert preceding["request"] == 0x0A, "0x12 follows 0x0A"
    assert call["t"] - preceding["t"] < 0.01

# Every 0x12 precedes every 0x13: no 0x12 occurs after the first 0x13.
assert max(c["t"] for c in r12) < min(c["t"] for c in r13)

# The first pass issues no 0x13; the second pass issues the 20-write block.
first_13 = min(c["t"] for c in r13)
block = [c for c in r13 if c["t"] - first_13 < 0.4]
assert len(block) == 20
between = [c for c in r13 if r12[0]["t"] < c["t"] < r12[1]["t"]]
assert not between, "no 0x13 between the two 0x12 calls"

# Last 0x12 -> 0x13 block -> channel start.
channel_start = min(c["t"] for c in r06)
assert max(c["t"] for c in block) < channel_start
assert 0.1 < first_13 - r12[1]["t"] < 0.3

print("UB320-i capture request-order checks: PASS "
      f"(0x12 at {r12[0]['t']:.3f}s,{r12[1]['t']:.3f}s; "
      f"first 0x13 at {first_13:.3f}s; 0x06 at {channel_start:.3f}s)")
