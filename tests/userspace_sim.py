"""Shared simulated UB320-i for the userspace tool tests (no hardware, no pyusb).

The simulated device answers control requests like the chip (via protocol.FakeDevice),
learns the session's XOR key from the 0x13 parameter writes, and serves the capture's
real records re-scrambled with that key through the bulk queue, optionally paced so
that clients can connect mid-stream.
"""
from __future__ import annotations

import importlib.util
import queue
import sys
import threading
import time
import types
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "userspace"))
from ub320i import protocol as p  # noqa: E402
from ub320i import ts  # noqa: E402

_src = (ROOT / "tests" / "test_ub320i_userspace_ts.py").read_text().split("# --- framer")[0]
_ns: dict = {"__file__": str(ROOT / "tests" / "x.py")}
exec(compile(_src, "ts_helpers", "exec"), _ns)
_chunks = _ns["bulk_chunks"](ROOT / "capture" / "ub320i-full-session.pcapng")
_records = []
_fr = ts.Framer(_records.append)
for _c in _chunks:
    _fr.push(_c)
PLAIN = [ts.descramble(r, 0x39) for r in _records[:6000]]   # before the capture's loss event


class SimDevice:
    mode = "ok"        # ok | nolock | badstartup | gone | badstart
    pace = 0.0         # seconds between bulk chunks (0 = all at once)
    nolock_channels: set = set()   # channels with no signal
    instances: list = []

    def __init__(self, detach=False, log=print):
        self.fake = p.FakeDevice(lock_after=1)
        self.chunks: "queue.Queue[bytes]" = queue.Queue()
        self.bulk_bytes = 0
        self.bulk_errors = 0
        self.gone = False
        self.key = None
        self.reader_started = False
        self.reader_stopped = False
        self.closed = False
        self.requests = []
        self.tuner_regs = {}
        self.tuned_channel = None
        self.tuned_history = []
        self._gen = 0
        SimDevice.instances.append(self)

    def open(self):
        pass

    def ctrl_in(self, req):
        self.requests.append(req)
        if SimDevice.mode == "gone" and req.request == p.REQ_GPIO:
            self.gone = True
            raise p.DeviceGone()
        if SimDevice.mode == "badstartup" and req.request == p.REQ_I2C_WRITE:
            return bytes([0] * req.length)
        if req.request == p.REQ_I2C_WRITE and (req.value & 0xFF) == 0xC0:
            self.tuner_regs[(req.value >> 8) & 0xFF] = req.index & 0xFF
        if req.request == p.REQ_I2C_WRITE and req.value == 0x01EE and req.index == 0x0002 \
                and {6, 7} <= set(self.tuner_regs):
            divider = (self.tuner_regs[6] << 8) | self.tuner_regs[7]
            self.tuned_channel = (divider - 0x67A0) // 336 + 13
            self.tuned_history.append(self.tuned_channel)
        if req.request == p.REQ_I2C_READ and req.value == 0x32EE and (
                SimDevice.mode == "nolock" or self.tuned_channel in SimDevice.nolock_channels):
            return bytes([1, 0x02])
        if SimDevice.mode == "badstart" and req.request == p.REQ_CHANNEL_START:
            return bytes([0])
        if req.request == p.REQ_PARAMETER and req.value != 0xFFFF:
            self.key = req.value >> 8
        return self.fake(req)

    def start_reader(self):
        self.reader_started = True
        self.reader_stopped = False
        self._gen += 1
        gen = self._gen
        stream = b"".join(b"\xC7" + q[1:4] + bytes(b ^ self.key for b in q[4:]) for q in PLAIN)
        blocks = [stream[i:i + 4096] for i in range(0, len(stream), 4096)]

        def feed():
            for block in blocks:
                if self.reader_stopped or self._gen != gen:
                    return
                self.bulk_bytes += len(block)
                self.chunks.put(block)
                if SimDevice.pace:
                    time.sleep(SimDevice.pace)

        if SimDevice.pace:
            threading.Thread(target=feed, daemon=True).start()
        else:
            feed()

    def stop_reader(self):
        self.reader_stopped = True
        self._gen += 1

    def close(self):
        self.closed = True


def load_cli():
    """Import userspace/ub320i_stream.py with the simulated device in place of pyusb."""
    mod = types.ModuleType("ub320i.device")
    mod.UsbDevice = SimDevice
    mod.ensure_warm = lambda *a, **k: None
    sys.modules["ub320i.device"] = mod
    spec = importlib.util.spec_from_file_location("ub320i_stream", ROOT / "userspace" / "ub320i_stream.py")
    cli = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(cli)
    return cli


def run_cli(cli, *args, mode="ok"):
    SimDevice.mode = mode
    SimDevice.instances.clear()
    return cli.main(list(args))
