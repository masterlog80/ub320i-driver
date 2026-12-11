#!/usr/bin/env python3
"""Pin userspace/ub320i/protocol.py to the committed Windows capture.

Requests are compared as (request, wValue, wIndex, wLength) tuples with
consecutive duplicates collapsed (the capture contains the vendor driver's
10 x 10 ms retries; the Python port retries identically but the capture shows
only what actually failed).
"""
from __future__ import annotations

import importlib.util
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "userspace"))
from ub320i import protocol as p  # noqa: E402

spec = importlib.util.spec_from_file_location(
    "caplist", ROOT / "scripts" / "list_ub320i_control_requests.py")
caplist = importlib.util.module_from_spec(spec)
spec.loader.exec_module(caplist)
items = [i for i in caplist.parse_control_setups(
    ROOT / "capture" / "ub320i-full-session.pcapng")
    if i["device"] == 8 and i["bm"] == 0xC0]


def cap_window(start, end, skip=()):
    return [(i["request"], i["value"], i["index"], i["length"])
            for i in items if start <= i["t"] < end and i["request"] not in skip]


def collapse(seq):
    out = []
    for t in seq:
        if not out or out[-1] != t:
            out.append(t)
    return out


def tuples(reqs):
    return [(r.request, r.value, r.index, r.length) for r in reqs]


def run(seq, device=None):
    dev = device or p.FakeDevice()
    delays = []
    actions = []
    events = []

    def ctrl(req):
        events.append(("req", req))
        return dev(req)

    result = p.drive(seq, ctrl, lambda s: delays.append(round(s * 1000)),
                     lambda a: (actions.append(a), events.append(("action", a))))
    return result, dev, delays, actions, events


# --- 1. startup == the capture's second (non-recovery) pass ------------------
def startup_with_chip_id():
    yield from p.read_chip_id()
    return (yield from p.startup())


report, dev, delays, _a, _e = run(startup_with_chip_id())
assert report == {"helper_calls": 1, "recovery": False, "capability": False,
                  "ok": True}, report
assert len(dev.requests) == 1 + 5 + 10 + 19 + 24, len(dev.requests)
ours = collapse(tuples(dev.requests))
capture = collapse(cap_window(42.60, 43.5615, skip=(0x1A,)))
assert ours == capture, (len(ours), len(capture),
                         [x for x in zip(ours, capture) if x[0] != x[1]][:3])
# GPIO phase delays 80/100/50/50/50 ms, helper sleeps after writes 1 and 18.
assert delays[:5] == [80, 100, 50, 50, 50], delays[:6]
assert delays.count(10) == 9 + 2, delays  # 9 capability retry gaps + 2 helper sleeps

# --- 2. tuner == the capture's retune of channel 22 --------------------------
ok, dev, delays, _a, _e = run(p.tune(22))
assert ok is True
assert tuples(dev.requests) == cap_window(46.6075, 46.6470), tuples(dev.requests)
assert delays == [30]
assert tuples(run(p.lock_status())[1].requests) == [(0x02, 0x32EE, 0, 2)]
raw, *_ = run(p.lock_status())
assert p.has_lock(raw) and not p.has_lock(0x02) and not p.has_lock(None)

# channel registers == every entry of the kernel's 56-channel table
table = re.findall(r"\{\s*(\d+),\s*(\d+),\s*0x([0-9a-f]+),\s*0x([0-9a-f]+)\s*\}",
                   (ROOT / "kernel" / "ub320i_tuner.h").read_text())
assert len(table) == 56
for ch, khz, r6, r7 in table:
    ch = int(ch)
    assert p.channel_khz(ch) == int(khz)
    assert p.channel_registers(ch) == (0x70, int(r6, 16), int(r7, 16)), ch
for bad in (12, 69):
    try:
        p.channel_registers(bad)
    except ValueError:
        pass
    else:
        raise AssertionError("out-of-range channel accepted")

# --- 3. parameter slots == the capture's 0x13 block ---------------------------
block = [i for i in items if i["request"] == 0x13 and 43.9 < i["t"] < 44.3]
assert len(block) == 20
cap_low = [b["value"] & 0xFF for b in block]
assert [p.parameter_low_byte(s) for s in range(16)] + [0x1E] * 4 == cap_low
high = bytes(b["value"] >> 8 for b in block[:16])
ok, dev, *_ = run(p.write_parameters(high))
assert ok is True and tuples(dev.requests) == [
    (0x13, b["value"], 0, 1) for b in block], "parameter block differs"
for bad in (b"", bytes(15), bytes(17)):
    try:
        run(p.write_parameters(bad))
    except ValueError:
        pass
    else:
        raise AssertionError("wrong parameter length accepted")

# --- 4. stream start == the captured start (prepare ... 0x12, 0x13, 0x06, run) -
_r, dev, delays, actions, events = run(p.stream_start(high))
reqs = tuples(dev.requests)
prepare = collapse(cap_window(43.5615, 43.72, skip=(0x1A, 0x12)))
assert reqs[:6] == prepare[:6], (reqs[:6], prepare[:6])
assert reqs[6] == (0x12, 0, 0, 1)
assert reqs[7:27] == [(0x13, b["value"], 0, 1) for b in block]
assert reqs[27:] == [(0x06, 0, 0, 1), (0x04, 0x40, 0, 2), (0x05, 0x0F40, 0, 2)] + \
    [(0x13, 0xFFFF, 0, 1)] * 3, reqs[27:]
# ... which is exactly what the capture sends at the channel start.
cap_tail = [t for t in cap_window(44.55, 44.60) if t[0] != 0x02]
i06 = cap_tail.index((0x06, 0, 0, 1))
assert cap_tail[i06:i06 + 6] == reqs[27:], (cap_tail[i06:i06 + 6], reqs[27:])
# the reader starts after the parameters and before channel start
kinds = [(k, v.request if k == "req" else v) for k, v in events]
reader_at = kinds.index(("action", "start_reader"))
assert kinds[reader_at - 1] == ("req", 0x13)
assert kinds[reader_at + 1] == ("req", 0x06)
assert delays[-2:] == [16, 16]  # arm gaps

# --- 5. stop and arm ------------------------------------------------------------
_r, dev, _d, actions, _e = run(p.stream_stop())
assert tuples(dev.requests) == [(0x07, 0, 0, 1)] and actions == ["stop_reader"]

# --- 6. retry semantics and error handling ----------------------------------------
class Flaky:
    def __init__(self, fail_first):
        self.n = 0
        self.fail_first = fail_first

    def __call__(self, req):
        self.n += 1
        if self.n <= self.fail_first:
            return bytes([0] * req.length)  # bad status
        return bytes([1] + [0] * (req.length - 1))


ok, dev, delays, *_ = run(p.i2c_write(p.REQ_I2C_WRITE, 0xEE, 0x05, b"\x01"), Flaky(3))
assert ok is True and dev.n == 4 and delays == [10, 10, 10]
ok, dev, delays, *_ = run(p.i2c_write(p.REQ_I2C_WRITE, 0xEE, 0x05, b"\x01"), Flaky(99))
assert ok is False and dev.n == 10 and len(delays) == 9

class Dead:
    def __call__(self, req):
        raise p.DeviceGone()

for seq in (p.i2c_write(p.REQ_I2C_WRITE, 0xEE, 5, b"\x01"), p.startup()):
    try:
        run(seq, Dead())
    except p.DeviceGone:
        pass
    else:
        raise AssertionError("DeviceGone must propagate, never be retried")

class FailPrepare(p.FakeDevice):
    def __call__(self, req):
        if req.request == p.REQ_FILTER_RESET:
            return bytes([0])
        return super().__call__(req)

try:
    run(p.stream_start(high), FailPrepare())
except p.StreamStartError:
    pass
else:
    raise AssertionError("a failed filter prepare must abort the start")

# --- 7. startup recovery path (first helper call fails, second works) --------------
class FailFirstHelper(p.FakeDevice):
    def __init__(self):
        super().__init__()
        self.helper_writes = 0

    def __call__(self, req):
        if req.request == p.REQ_I2C_WRITE and (req.value & 0xFF) == 0xEE and \
                (req.value >> 8) == 0x01 and req.index == 0x01 and self.helper_writes < 99:
            self.helper_writes += 1
            if self.helper_writes <= 10:
                self.requests.append(req)
                return bytes([0, 0])  # 10 failed attempts: first helper aborts
        return super().__call__(req)

report, dev, delays, *_ = run(p.startup(), FailFirstHelper())
assert report["recovery"] is True and report["helper_calls"] == 2 and report["ok"]
gpio = [r for r in dev.requests if r.request == p.REQ_GPIO]
assert [r.value for r in gpio][5:10] == [0x0400, 0xF000, 0x0808, 0x0C00, 0xF4F4], \
    [hex(r.value) for r in gpio]
assert 200 in delays

# --- 8. signal quality: tables equal the kernel's C function for every input ---------
import shutil
import subprocess
import tempfile

cc = shutil.which("cc") or shutil.which("gcc")
if cc:
    with tempfile.TemporaryDirectory() as tmp:
        c_src = Path(tmp) / "q.c"
        c_src.write_text(
            '#include <stdio.h>\n#include "%s"\nint main(void){for(int a=0;a<2;a++)'
            'for(unsigned r=0;r<1024;r++)printf("%%d %%u %%u\\n",a,r,'
            '(unsigned)ub320i_frontend_quality_from_raw(a,r));return 0;}\n'
            % (ROOT / "kernel" / "ub320i_frontend_status.h"))
        exe = Path(tmp) / "q"
        subprocess.run([cc, "-O1", "-std=c11", "-o", str(exe), str(c_src)], check=True)
        out = subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout
    rows = [tuple(map(int, line.split())) for line in out.splitlines()]
    assert len(rows) == 2048
    for alt, raw, value in rows:
        assert p.quality_from_raw(bool(alt), raw) == value, (alt, raw, value)

# the read sequence: lock (EE:32), then EE:20, 21, 22, D8, D9 (kernel order)
dev = p.FakeDevice()
res = p.drive(p.quality(), dev, lambda s: None)
assert tuples(dev.requests) == [(0x02, (reg << 8) | 0xEE, 0, 2)
                                for reg in (0x32, 0x20, 0x21, 0x22, 0xD8, 0xD9)]
assert res == (True, 100, 0x0A)                      # raw 0x20 is below the first threshold

dev = p.FakeDevice()
dev.ee_regs.update({0xD8: 0x00, 0xD9: 0x6F})         # mode 0, raw 0x6f
assert p.drive(p.quality(), dev, lambda s: None)[1] == p.quality_from_raw(False, 0x6F) != 100
dev = p.FakeDevice()
dev.ee_regs.update({0x21: 0x04, 0xD8: 0x01, 0xD9: 0x00})   # alternate mode, raw 0x100
assert p.drive(p.quality(), dev, lambda s: None)[1] == 0

dev = p.FakeDevice(lock_after=99)                     # never locked: one read, quality 0
assert p.drive(p.quality(), dev, lambda s: None) == (False, 0, 0x02)
assert len(dev.requests) == 1

print("UB320-i userspace protocol sequences match the capture: PASS "
      f"(startup {1 + 5 + 10 + 19 + 24} requests, 56 tuner channels, 20 parameters)")
