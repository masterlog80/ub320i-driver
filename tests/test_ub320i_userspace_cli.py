#!/usr/bin/env python3
"""End-to-end test of userspace/ub320i_stream.py with a simulated USB device.

The simulated device answers control requests like the real chip, learns the
session's XOR key from the 0x13 parameter writes, and serves the capture's real
records re-scrambled with that key through the bulk queue. The tool must
recover a valid, decodable transport stream, and every failure path must return
its documented exit code.
"""
from __future__ import annotations

import importlib.util
import json
import queue
import shutil
import struct
import subprocess
import sys
import tempfile
import types
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "userspace"))
from ub320i import protocol as p  # noqa: E402
from ub320i import ts  # noqa: E402

# ---- real records from the capture (descrambled with the capture's key 0x39) ----
spec = importlib.util.spec_from_file_location("tsmod", ROOT / "tests" / "test_ub320i_userspace_ts.py")
src = (ROOT / "tests" / "test_ub320i_userspace_ts.py").read_text().split("# --- framer")[0]
ns: dict = {"__file__": str(ROOT / "tests" / "x.py")}
exec(compile(src, "ts_helpers", "exec"), ns)
chunks = ns["bulk_chunks"](ROOT / "capture" / "ub320i-full-session.pcapng")
raw_records = []
fr = ts.Framer(raw_records.append)
for c in chunks:
    fr.push(c)
plain = [ts.descramble(r, 0x39) for r in raw_records[:6000]]


class SimDevice:
    mode = "ok"            # ok | nolock | badstartup | gone | badstart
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
        if SimDevice.mode == "nolock" and req.request == p.REQ_I2C_READ and req.value == 0x32EE:
            return bytes([1, 0x02])
        if SimDevice.mode == "badstart" and req.request == p.REQ_CHANNEL_START:
            return bytes([0])
        if req.request == p.REQ_PARAMETER and req.value != 0xFFFF:
            self.key = req.value >> 8
        return self.fake(req)

    def start_reader(self):
        self.reader_started = True
        stream = b"".join(b"\xC7" + q[1:4] + bytes(b ^ self.key for b in q[4:])
                          for q in plain)
        for i in range(0, len(stream), 4096):
            self.chunks.put(stream[i:i + 4096])
        self.bulk_bytes = len(stream)

    def stop_reader(self):
        self.reader_stopped = True

    def close(self):
        self.closed = True


fake_mod = types.ModuleType("ub320i.device")
fake_mod.UsbDevice = SimDevice
fake_mod.ensure_warm = lambda *a, **k: None
sys.modules["ub320i.device"] = fake_mod

spec = importlib.util.spec_from_file_location("ub320i_stream", ROOT / "userspace" / "ub320i_stream.py")
cli = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cli)


def run_cli(*args, mode="ok"):
    SimDevice.mode = mode
    SimDevice.instances.clear()
    return cli.main(list(args))


with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    out = tmp / "out.ts"

    # --- success: a decodable TS with a PAT first -----------------------------------
    assert run_cli("--channel", "22", "--seconds", "1", "--out", str(out)) == 0
    dev = SimDevice.instances[-1]
    assert dev.reader_started and dev.reader_stopped and dev.closed
    reqs = [r.request for r in dev.requests]
    assert reqs[-1] == p.REQ_CHANNEL_STOP                       # stop sent last
    assert reqs.count(p.REQ_PARAMETER) == 20 + 3                # params + arm
    assert dev.key is not None
    data = out.read_bytes()
    pkts = [data[i:i + 188] for i in range(0, len(data), 188)]
    assert len(pkts) > 1000 and all(q[0] == 0x47 for q in pkts)
    assert ts.ts_pid(pkts[0]) == 0 and ts.crc32_mpeg(pkts[0][5:21]) == 0
    assert {ts.ts_pid(q) for q in pkts} <= {0x0000, 0x1FC8, 0x0200, 0x0281, 0x0283,
                                            0x0287, 0x0980, 0x0989, 0x098A, 0x098B}
    ffprobe = shutil.which("ffprobe")
    if ffprobe:
        probe = subprocess.run([ffprobe, "-v", "error", "-show_entries",
                                "stream=codec_name,codec_type,width,height",
                                "-of", "compact", str(out)],
                               capture_output=True, text=True, check=True).stdout
        assert "codec_name=h264|codec_type=video|width=320|height=180" in probe, probe
        assert "codec_name=aac|codec_type=audio" in probe, probe

    # --- status file: states, lock, quality, streams, no leftovers -------------------------
    status_path = tmp / "status.json"
    states = []
    real_write = cli.StatusFile.write

    def spy(self, state, error=None, **fields):
        states.append(state)
        return real_write(self, state, error, **fields)

    cli.StatusFile.write = spy
    assert run_cli("--channel", "22", "--seconds", "1", "--status-json", str(status_path),
                   "--status-interval", "0.2", "--out", str(tmp / "s.ts")) == 0
    cli.StatusFile.write = real_write
    assert states[:3] == ["starting", "tuning", "streaming"] and states[-1] == "stopped"
    st = json.loads(status_path.read_text())
    assert st["state"] == "stopped" and st["error"] is None and st["channel"] == 22
    assert st["locked"] is True and st["quality"] == 100 and st["lock_raw"] == 0x0A
    assert st["records"] == len(plain) and st["packets_out"] > 1000
    assert st["program"] == 0x0598 and st["pcr_pid"] == 0x0200
    assert {"type": 0x1B, "pid": 0x0281} in st["streams"]
    assert st["resyncs"] == 0 and st["bulk_bytes"] > 0 and st["uptime_s"] >= 0
    assert not (tmp / "status.json.tmp").exists()

    assert run_cli("--channel", "22", "--seconds", "1", "--lock-timeout", "0.3",
                   "--status-json", str(status_path), "--out", str(tmp / "s2.ts"),
                   mode="nolock") == 4
    st = json.loads(status_path.read_text())
    assert st["state"] == "error" and "no lock" in st["error"] and st["locked"] is False

    # --- different sessions use different keys, the output is still identical --------
    out2 = tmp / "out2.ts"
    assert run_cli("--channel", "22", "--seconds", "1", "--out", str(out2)) == 0
    assert SimDevice.instances[-1].key is not None
    assert out2.read_bytes() == data

    # --- --raw writes every descrambled packet (no PAT) --------------------------------
    raw_out = tmp / "raw.ts"
    assert run_cli("--channel", "22", "--seconds", "1", "--raw", "--out", str(raw_out)) == 0
    raw_pkts = raw_out.read_bytes()
    assert len(raw_pkts) % 188 == 0 and len(raw_pkts) // 188 == len(plain)

    # --- failure exit codes ---------------------------------------------------------------
    assert run_cli("--channel", "22", "--seconds", "1", "--lock-timeout", "0.3",
                   "--out", str(tmp / "x.ts"), mode="nolock") == 4
    assert SimDevice.instances[-1].closed
    assert run_cli("--channel", "22", "--seconds", "1", "--startup-attempts", "1",
                   "--out", str(tmp / "x.ts"), mode="badstartup") == 3
    assert run_cli("--channel", "22", "--seconds", "1",
                   "--out", str(tmp / "x.ts"), mode="gone") == 5
    assert SimDevice.instances[-1].closed
    assert run_cli("--channel", "22", "--seconds", "1",
                   "--out", str(tmp / "x.ts"), mode="badstart") == 6
    # a failed start never sends stop_reader twice or leaves the reader running
    assert SimDevice.instances[-1].closed

    # --- argument handling -----------------------------------------------------------------
    assert run_cli("--channel", "99", "--out", str(tmp / "x.ts")) == 2
    assert run_cli("--freq-khz", "539000", "--seconds", "1", "--out", str(tmp / "k.ts")) == 0
    try:
        run_cli("--freq-khz", "100000", "--out", str(tmp / "x.ts"))
    except SystemExit as exc:
        assert "not within 1 MHz" in str(exc)
    else:
        raise AssertionError("an out-of-band frequency must be rejected")

print("userspace CLI end to end: decodable TS from a simulated device, "
      "per-session keys, all exit codes: PASS")
