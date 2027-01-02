#!/usr/bin/env python3
"""tests/test_no_personal_data.sh must pass on a clean repository and fail on each kind of leak."""
from __future__ import annotations

import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GUARD = ROOT / "tests" / "test_no_personal_data.sh"


def pcapng(transfers) -> bytes:
    """A minimal USBPcap-style pcapng: one packet per transfer type (1 = interrupt, 3 = bulk)."""
    def block(btype, body):
        total = 12 + len(body) + (-len(body)) % 4
        return struct.pack("<II", btype, total) + body + b"\0" * ((-len(body)) % 4) + struct.pack("<I", total)
    out = block(0x0A0D0D0A, struct.pack("<IHHq", 0x1A2B3C4D, 1, 0, -1))
    out += block(1, struct.pack("<HHI", 249, 0, 0))                       # IDB: link type 249 (USBPcap)
    for t in transfers:
        usb = struct.pack("<HQIHBHHBBI", 27, 1, 0, 0, 1, 1, 8, 0x81, t, 0)
        out += block(6, struct.pack("<IIIII", 0, 0, 0, len(usb), len(usb)) + usb)
    return out


def repo_with(files: dict) -> Path:
    tmp = Path(tempfile.mkdtemp(prefix="guard-"))
    (tmp / "tests").mkdir()
    shutil.copy(GUARD, tmp / "tests" / GUARD.name)
    for name, content in files.items():
        path = tmp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content if isinstance(content, bytes) else content.encode())
    for cmd in (["init", "-q"], ["add", "-A"], ["-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "t"]):
        subprocess.run(["git", *cmd], cwd=tmp, check=True, capture_output=True)
    return tmp


def run(files) -> subprocess.CompletedProcess:
    tmp = repo_with(files)
    try:
        return subprocess.run(["sh", "tests/test_no_personal_data.sh"], cwd=tmp, capture_output=True, text=True)
    finally:
        shutil.rmtree(tmp)


# fragments so that this file does not trip the guard in the real repository
name = "lor" + "enzo"
token = "ghp_" + "A1b2C3d4" * 5
ok = run({"README.md": "A tuner driver.\n", "capture/ub320i-full-session.pcapng": pcapng([3] * 200 + [1] * 5)})
assert ok.returncode == 0 and "PASS" in ok.stdout, ok.stderr

bad = run({"notes.md": f"scp {name}@192.168.10.3:repo .\n"})
assert bad.returncode == 1 and "personal identifiers" in bad.stderr, (bad.stdout, bad.stderr)

bad = run({"docs/x.md": f"see /home/{name}/build\n"})
assert bad.returncode == 1 and "personal identifiers" in bad.stderr

bad = run({"script.sh": f"TOKEN={token}\n"})
assert bad.returncode == 1 and "secret-looking" in bad.stderr

bad = run({"capture/ub320i-full-session.pcapng": pcapng([3] * 50 + [1] * 200)})
assert bad.returncode == 1 and "interrupt" in bad.stderr, (bad.stdout, bad.stderr)

# the real repository passes too
real = subprocess.run(["sh", str(GUARD)], cwd=ROOT, capture_output=True, text=True)
assert real.returncode == 0, real.stderr

print("personal-data guard: passes clean repos, catches identifiers, tokens and keyboard-style captures: PASS")
