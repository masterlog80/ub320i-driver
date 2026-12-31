#!/usr/bin/env python3
"""A stream that stops delivering must end for its clients, and a failing bulk
reader must take the service down instead of leaving it "streaming"."""
from __future__ import annotations

import sys
import threading
import time
import types
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import userspace_sim as sim  # noqa: E402

from ub320i import device  # noqa: E402
from ub320i.daemon import TunerDaemon  # noqa: E402

# ===== 1. data stops: the client gets EOF, the tuner stays usable ================
sim.PLAIN = sim.PLAIN[:200]                      # a short burst, then silence
daemon = TunerDaemon(sim.SimDevice(), log=lambda m: None, sleep=lambda s: time.sleep(min(s, 0.002)),
                     lock_timeout=0.3, stall_timeout=0.5, status_interval=0.1)
daemon.init_device()
daemon.start_supervisor()
client = daemon.subscribe(22)
end = time.time() + 5
block = b""
while block is not None and time.time() < end:
    try:
        block = client.get(timeout=0.2)
    except Exception:  # noqa: BLE001 - queue.Empty
        pass
assert block is None, "stalled stream never ended"
assert daemon.state == "idle" and "stalled" in daemon.error
assert daemon.probe(22)["locked"]
daemon.shutdown()


# ===== 2. bulk read errors: only consecutive ones count, then the device is gone ==
class USBError(Exception):
    errno = 5


class Timeout(USBError):
    errno = 110                                # ETIMEDOUT: no data yet, not a failure


class RecordingEvent(threading.Event):
    """A stop event that records every pause the read loop asks for (and does not sleep)."""

    def __init__(self):
        super().__init__()
        self.waits = []

    def wait(self, timeout=None):
        self.waits.append(timeout)
        return self.is_set()


def read_with(pattern):
    """Run the real read loop over a scripted device; returns the UsbDevice.

    pattern items: True = data, False = a read error, "timeout" = a read timeout.
    """
    usb = device.UsbDevice(log=lambda m: None)
    usb._stop = RecordingEvent()
    script = iter(pattern)

    def read(*_args, **_kwargs):
        ok = next(script, None)
        if ok is None:
            usb._stop.set()
            return b""
        if ok == "timeout":
            raise Timeout()
        if not ok:
            raise USBError()
        return b"x"

    usb.dev = types.SimpleNamespace(read=read)
    usb._read_loop()
    return usb


device._usb = lambda: (types.SimpleNamespace(USBError=USBError), None)
assert not read_with(([False] * 40 + [True]) * 3).gone      # 120 errors, never 50 in a row
assert read_with([False] * 60).gone

# ===== 3. a pause between failed reads: a brief hiccup is ridden out, not fatal at once ====
usb = read_with([False] * 60)
waits = usb._stop.waits
assert usb.gone and len(waits) == 50, len(waits)          # the 51st failure gives up, no pause
assert all(w == device.READ_ERROR_PAUSE_S for w in waits)
assert sum(waits) >= 0.9, sum(waits)                      # ~1 s of patience, not microseconds

usb = read_with([False] * 30 + [True] + [False] * 30)     # a success resets the count
assert not usb.gone and len(usb._stop.waits) == 60

usb = read_with(["timeout"] * 80 + [False] * 5)           # timeouts: no failure count, no pause
assert not usb.gone and len(usb._stop.waits) == 5 and usb.bulk_errors == 5

print("userspace stall handling: stalled stream ends, persistent bulk errors are fatal: PASS")
