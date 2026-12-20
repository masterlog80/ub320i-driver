#!/usr/bin/env python3
"""userspace/ub320i/ts.py against the capture and against the C implementation."""
from __future__ import annotations

import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "userspace"))
from ub320i import ts  # noqa: E402

KEY = 0x39


def bulk_chunks(path: Path):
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
    return chunks


# --- framer: identical to the kernel framer's result on the capture -----------
chunks = bulk_chunks(ROOT / "capture" / "ub320i-full-session.pcapng")
records = []
framer = ts.Framer(records.append)
for chunk in chunks:
    framer.push(chunk)
assert framer.records == len(records) == 18856, framer.records
assert framer.duplicated_tails == 1
assert framer.resyncs == 0 and framer.discarded == 0
assert len(framer.buf) == 144
assert all(r[0] == 0xC7 and len(r) == 188 for r in records)

# Garbage in front is discarded until three aligned syncs; tiny pushes work.
out2 = []
f2 = ts.Framer(out2.append)
stream = bytes(range(1, 90)) + b"".join(records[:6])
for i in range(0, len(stream), 37):
    f2.push(stream[i:i + 37])
assert out2 and out2[0] == records[0] and f2.discarded >= 89
assert out2 == records[:len(out2)]

# --- descramble -----------------------------------------------------------------
rec = records[100]
dec = ts.descramble(rec, KEY)
assert dec[0] == 0x47 and dec[1:4] == rec[1:4]
assert dec[4:] == bytes(b ^ KEY for b in rec[4:])
assert ts.descramble(rec, 0) == b"\x47" + rec[1:]   # zero key: only the sync byte
assert ts.descramble(b"\xc7" + dec[1:], KEY)[4:] == bytes(b ^ KEY for b in dec[4:])

packets = [ts.descramble(r, KEY) for r in records]

# --- PMT / PAT --------------------------------------------------------------------
pmt_pkt = next(q for q in packets if ts.ts_pid(q) == ts.PMT_PID and q[1] & 0x40)
info = ts.parse_pmt_packet(pmt_pkt)
assert info.program == 0x0598 and info.pcr_pid == 0x0200
assert (0x1B, 0x0281) in info.streams and (0x0F, 0x0283) in info.streams
bad = bytearray(pmt_pkt)
bad[20] ^= 1
assert ts.parse_pmt_packet(bytes(bad)) is None             # CRC
assert ts.parse_pmt_packet(b"\xc7" + pmt_pkt[1:]) is None  # sync
nostart = bytearray(pmt_pkt)
nostart[1] &= ~0x40 & 0xFF
assert ts.parse_pmt_packet(bytes(nostart)) is None         # not a payload start
pat = ts.build_pat_packet(0x0598, 0x1FC8, 1, 5)
assert pat[0] == 0x47 and pat[3] & 0x0F == 5 and ts.crc32_mpeg(pat[5:21]) == 0
assert ts.crc32_mpeg(b"123456789") == 0x0376E6E7

# --- recorder passthrough (keep_all) and a PAT sent by the chip itself ------------------------
out_all = []
rec_all = ts.Recorder(out_all.append, keep_all=True)
for q in packets:
    rec_all.feed(q)
pids_all = {ts.ts_pid(q) for q in out_all}
assert rec_all.dropped < 200 and len(out_all) > 12919          # only pre-PMT packets dropped
assert {0x0010, 0x0011, 0x0027} & pids_all                     # SI tables pass through
assert sum(1 for q in out_all if ts.ts_pid(q) == 0) == rec_all.pat_out > 100

real_pat = ts.build_pat_packet(0x0598, 0x1FC8, 7, 0)
out_rp = []
rec_rp = ts.Recorder(out_rp.append, keep_all=True)
rec_rp.feed(real_pat)                                          # the chip sends a PAT first
for q in packets[:3000]:
    rec_rp.feed(q)
assert rec_rp.real_pat and rec_rp.pat_out == 0                 # so none is synthesized
assert sum(1 for q in out_rp if ts.ts_pid(q) == 0) == 1        # and exactly the chip's is passed

# --- recorder: byte-identical to the C implementation (tools/ub320i_capture) ----------
cc = shutil.which("cc") or shutil.which("gcc")
if cc:
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        tool = tmp / "ub320i_capture"
        subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu11",
                        "-o", str(tool), str(ROOT / "tools" / "ub320i_capture.c")],
                       check=True)
        src, c_out = tmp / "in.ts", tmp / "c.ts"
        src.write_bytes(b"".join(packets))
        subprocess.run([str(tool), "--replay", str(src), str(c_out)],
                       check=True, capture_output=True)
        py_out = bytearray()
        rec_py = ts.Recorder(lambda q: py_out.extend(q))
        for q in packets:
            rec_py.feed(q)
        assert bytes(py_out) == c_out.read_bytes(), "Python and C recorders differ"
        assert rec_py.pat_out > 100 and rec_py.dropped > 0
    print("userspace TS: framer = kernel framer (18856 records), recorder = C recorder "
          f"byte for byte ({len(py_out) // 188} packets): PASS")
else:
    print("userspace TS: framer/descramble/PMT checks PASS (no C compiler: recorder cross-check skipped)")
