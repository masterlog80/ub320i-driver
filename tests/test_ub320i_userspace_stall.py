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


def read_with(pattern):
    """Run the real read loop over a scripted device; returns the UsbDevice."""
    usb = device.UsbDevice(log=lambda m: None)
    script = iter(pattern)

    def read(*_args, **_kwargs):
        ok = next(script, None)
        if ok is None:
            usb._stop.set()
            return b""
        if not ok:
            raise USBError()
        return b"x"

    usb.dev = types.SimpleNamespace(read=read)
    usb._read_loop()
    return usb


device._usb = lambda: (types.SimpleNamespace(USBError=USBError), None)
assert not read_with(([False] * 40 + [True]) * 3).gone      # 120 errors, never 50 in a row
assert read_with([False] * 60).gone

print("userspace stall handling: stalled stream ends, persistent bulk errors are fatal: PASS")
