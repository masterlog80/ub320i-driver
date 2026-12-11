#!/usr/bin/env python3
"""userspace/ub320i_tscheck.py: clean data passes, real and injected damage is caught."""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "userspace"))
from ub320i import ts  # noqa: E402
import ub320i_tscheck as chk  # noqa: E402

src = (ROOT / "tests" / "test_ub320i_userspace_ts.py").read_text().split("# --- framer")[0]
ns: dict = {"__file__": str(ROOT / "tests" / "x.py")}
exec(compile(src, "ts_helpers", "exec"), ns)
chunks = ns["bulk_chunks"](ROOT / "capture" / "ub320i-full-session.pcapng")
records = []
framer = ts.Framer(records.append)
for c in chunks:
    framer.push(c)


def record(recs) -> bytes:
    out = bytearray()
    rec = ts.Recorder(lambda q: out.extend(q))
    for r in recs:
        rec.feed(ts.descramble(r, 0x39))
    return bytes(out)


clean = record(records[:6000])      # before the capture's USB-cancel loss event
full = record(records)

# --- clean data passes -------------------------------------------------------------
res = chk.check(clean)
assert res["ok"], res["problems"]
assert res["bad_sync"] == 0 and res["trailing_bytes"] == 0 and not res["cc_errors"]
assert res["pat"] == {"program": 0x0598, "pmt_pid": 0x1FC8}
assert res["pmt"]["program"] == 0x0598 and res["pmt"]["pcr_pid"] == 0x0200
assert {"type": 0x1B, "pid": 0x0281} in res["pmt"]["streams"]
assert res["duration_s"] is not None and 5 < res["duration_s"] < 60
assert res["pids"]["0x0281"] > res["pids"]["0x0283"] > 0

# --- the real capture contains one packet-loss event (URB cancel/resubmit) -----------
res_full = chk.check(full)
assert not res_full["ok"]
assert res_full["cc_errors"].get("0x1fc8") == 1, res_full["cc_errors"]
assert any("continuity gaps" in p for p in res_full["problems"])
assert res_full["pat"] and res_full["pmt"]                  # structure is still fine

# --- injected damage -------------------------------------------------------------------
pk = [clean[i:i + 188] for i in range(0, len(clean), 188)]

bad_sync = bytearray(clean)
bad_sync[188 * 10] = 0x00
r = chk.check(bytes(bad_sync))
assert not r["ok"] and r["bad_sync"] == 1 and any("bad sync" in p for p in r["problems"])

no_pat = b"".join(q for q in pk if ts.ts_pid(q) != 0)
r = chk.check(no_pat)
assert not r["ok"] and any("no valid PAT" in p for p in r["problems"])

r = chk.check(clean + b"\x47" * 10)
assert not r["ok"] and r["trailing_bytes"] == 10

dropped = [q for i, q in enumerate(pk)]
video = [i for i, q in enumerate(pk) if ts.ts_pid(q) == 0x0281]
for i in video[::50]:
    dropped[i] = b""
r = chk.check(b"".join(dropped))
assert not r["ok"] and r["cc_errors"].get("0x0281", 0) >= 5, r["cc_errors"]

no_pmt = b"".join(q for q in pk if ts.ts_pid(q) != 0x1FC8)
r = chk.check(no_pmt)
assert not r["ok"] and any("no valid PMT" in p for p in r["problems"])

r = chk.check(b"")
assert not r["ok"] and "no packets" in r["problems"]

# --- command line: exit codes and JSON -----------------------------------------------------
tool = ROOT / "userspace" / "ub320i_tscheck.py"
with tempfile.TemporaryDirectory() as tmp:
    good, badf = Path(tmp) / "good.ts", Path(tmp) / "bad.ts"
    good.write_bytes(clean)
    badf.write_bytes(bytes(bad_sync))
    ok = subprocess.run([sys.executable, str(tool), str(good)], capture_output=True, text=True)
    assert ok.returncode == 0 and "RESULT: OK" in ok.stdout, ok.stdout
    assert "PAT: {'program': 1432, 'pmt_pid': 8136}" in ok.stdout
    ko = subprocess.run([sys.executable, str(tool), str(badf)], capture_output=True, text=True)
    assert ko.returncode == 1 and "RESULT: PROBLEMS" in ko.stdout
    js = subprocess.run([sys.executable, str(tool), str(good), "--json"],
                        capture_output=True, text=True, check=True)
    assert json.loads(js.stdout)["ok"] is True

print("userspace TS checker: clean data passes, the capture's loss event and "
      "injected damage are caught, exit codes and JSON: PASS")
