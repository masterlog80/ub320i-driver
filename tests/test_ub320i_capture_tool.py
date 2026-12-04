#!/usr/bin/env python3
"""End-to-end check of tools/ub320i_capture.c in --replay mode.

The committed capture is descrambled (payload XOR 0x39), fed through the
recorder, and the output must be a self-contained TS: a valid synthesized PAT
first and repeated, the PMT/PCR/elementary PIDs, and (when ffprobe/ffmpeg are
installed) H.264 video and AAC audio that actually decode.
"""
from __future__ import annotations

import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KEY = 0x39


def bulk_stream(path: Path) -> bytes:
    data = path.read_bytes()
    pos, chunks = 0, []
    while pos + 12 <= len(data):
        btype, blen = struct.unpack_from("<II", data, pos)
        if blen < 12:
            break
        if btype == 6:
            _i, _h, _l, cap, _o = struct.unpack_from("<IIIII", data, pos + 8)
            pkt = data[pos + 28:pos + 28 + cap]
            if len(pkt) >= 27:
                hl, _a, _s, _f, info, _b, dev, ep, xfer, _d = struct.unpack_from(
                    "<HQIHBHHBBI", pkt, 0)
                if xfer == 3 and dev == 8 and ep == 0x81 and (info & 1) and len(pkt) > hl:
                    chunks.append(bytes(pkt[hl:]))
        pos += (blen + 3) & ~3
    return b"".join(chunks)


def crc32(buf: bytes) -> int:
    crc = 0xFFFFFFFF
    for b in buf:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if crc & 0x80000000 \
                else (crc << 1) & 0xFFFFFFFF
    return crc


cc = shutil.which("cc") or shutil.which("gcc")
if not cc:
    print("SKIP: no C compiler")
    sys.exit(0)

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    tool = tmp / "ub320i_capture"
    subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu11",
                    "-o", str(tool), str(ROOT / "tools" / "ub320i_capture.c")],
                   check=True)

    raw = bulk_stream(ROOT / "capture" / "ub320i-full-session.pcapng")
    recs = [raw[i:i + 188] for i in range(0, len(raw) - 187, 188) if raw[i] == 0xC7]
    src = tmp / "descrambled.ts"
    src.write_bytes(b"".join(b"\x47" + r[1:4] + bytes(b ^ KEY for b in r[4:])
                             for r in recs))
    out = tmp / "out.ts"
    res = subprocess.run([str(tool), "--replay", str(src), str(out)],
                         capture_output=True, text=True, check=True)
    assert "program 0x0598" in res.stdout, res.stdout
    assert "PCR PID 0x0200" in res.stdout, res.stdout

    ts = out.read_bytes()
    assert len(ts) % 188 == 0 and len(ts) > 188 * 1000
    packets = [ts[i:i + 188] for i in range(0, len(ts), 188)]
    pid = lambda p: ((p[1] & 0x1F) << 8) | p[2]

    # First packet is a valid PAT for the PMT's program; PATs repeat.
    first = packets[0]
    assert pid(first) == 0 and first[1] & 0x40 and first[4] == 0
    sec = first[5:5 + 3 + 13]
    assert sec[0] == 0 and crc32(sec) == 0
    assert (sec[8] << 8 | sec[9]) == 0x0598
    assert (((sec[10] & 0x1F) << 8) | sec[11]) == 0x1FC8
    pats = [p for p in packets if pid(p) == 0]
    assert len(pats) > 100
    ccs = [p[3] & 0xF for p in pats]
    assert all((b - a) % 16 == 1 for a, b in zip(ccs, ccs[1:]))  # PAT cc increments

    # Only the PMT, PCR and elementary PIDs survive.
    keep = {0x0000, 0x1FC8, 0x0200, 0x0281, 0x0283, 0x0287, 0x0980, 0x0989,
            0x098A, 0x098B}
    assert {pid(p) for p in packets} <= keep, sorted(hex(pid(p)) for p in packets)
    assert 0x0281 in {pid(p) for p in packets} and 0x0283 in {pid(p) for p in packets}

    print("capture tool replay: PAT/PMT handling OK "
          f"({len(packets)} packets, {len(pats)} PATs)")

    ffprobe, ffmpeg = shutil.which("ffprobe"), shutil.which("ffmpeg")
    if ffprobe and ffmpeg:
        probe = subprocess.run(
            [ffprobe, "-v", "error", "-show_entries",
             "stream=codec_name,codec_type,width,height", "-of", "compact", str(out)],
            capture_output=True, text=True, check=True).stdout
        assert "codec_name=h264|codec_type=video|width=320|height=180" in probe, probe
        assert "codec_name=aac|codec_type=audio" in probe, probe
        import re
        log = subprocess.run(
            [ffmpeg, "-i", str(out), "-map", "0:v:0", "-t", "20", "-f", "null", "-"],
            capture_output=True, text=True).stderr
        counts = [int(n) for n in re.findall(r"frame=\s*(\d+)", log)]
        assert counts and max(counts) >= 200, (counts[-3:], log[-200:])  # ~15 fps x 20 s
        audio = subprocess.run(
            [ffmpeg, "-i", str(out), "-map", "0:a:0", "-t", "20", "-f", "null", "-"],
            capture_output=True, text=True).stderr
        assert re.search(r"time=00:00:(1[5-9]|20)", audio), audio[-200:]
        print("ffprobe/ffmpeg: H.264 320x180 video + AAC audio decode: PASS")
    else:
        print("SKIP ffprobe/ffmpeg checks: not installed")
