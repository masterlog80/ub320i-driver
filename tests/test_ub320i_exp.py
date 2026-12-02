#!/usr/bin/env python3
"""Check scripts/ub320i_exp.py sequences against the committed capture."""
from __future__ import annotations

import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def load(name, rel):
    spec = importlib.util.spec_from_file_location(name, ROOT / rel)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


exp = load("ub320i_exp", "scripts/ub320i_exp.py")
cap = load("list_ub320i_control_requests",
           "scripts/list_ub320i_control_requests.py")

items = [i for i in cap.parse_control_setups(
    ROOT / "capture" / "ub320i-full-session.pcapng")
    if i["device"] == 8 and i["bm"] == 0xC0]


def window(start, end):
    return [(i["request"], i["value"], i["index"], i["length"])
            for i in items if start <= i["t"] <= end]


def as_tuples(reqs):
    return [(r.request, r.value, r.index, r.length) for r in reqs]


# 1. Right after the channel start the capture sends three 0x13 0xFFFF.
after_start = [t for t in window(44.55, 44.60) if t[0] == 0x13]
assert after_start == as_tuples(exp.requests_only(exp.expand("ffff", 3)))

# 2. Both restart cycles are exactly the `cycle` macro (lock polls excluded).
for start, end in ((46.046, 46.20), (46.647, 46.80)):
    seen = [t for t in window(start, end) if t[0] != 0x02]
    assert seen == as_tuples(exp.requests_only(exp.expand("cycle"))), (
        start, seen)

# 3. Single steps and their argument handling.
assert as_tuples(exp.requests_only(exp.expand("reset"))) == [(0x09, 0x0100, 0, 1)]
assert as_tuples(exp.requests_only(exp.expand("rd40"))) == [(0x04, 0x0040, 0, 2)]
assert as_tuples(exp.requests_only(exp.expand("runbit"))) == [(0x05, 0x0F40, 0, 2)]
assert len(exp.requests_only(exp.expand("ffff", 5))) == 5
try:
    exp.expand("raw")
except ValueError:
    pass
else:
    raise AssertionError("free-form commands must not exist")

# 4. Dry run never touches USB (pyusb is imported lazily).
assert exp.run(exp.expand("cycle"), dry_run=True) == 0

print("UB320-i experiment sequences match the capture: PASS")
