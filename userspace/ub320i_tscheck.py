#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check that a recorded one-seg TS is structurally sound, with no ffmpeg needed.

  ub320i_tscheck.py recording.ts [--json]

Reports sync errors, the PAT and PMT (CRC-verified), per-PID packet counts,
continuity-counter gaps and the stream duration from the PCR. Exit code 0 when
the file has a valid PAT and PMT, no sync errors and no continuity gaps on the
PMT-listed streams; 1 otherwise.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ub320i import ts  # noqa: E402


def _pcr(pkt: bytes):
    afc = (pkt[3] >> 4) & 3
    if afc & 2 and pkt[4] >= 7 and pkt[5] & 0x10:
        base = (pkt[6] << 25) | (pkt[7] << 17) | (pkt[8] << 9) | (pkt[9] << 1) | (pkt[10] >> 7)
        ext = ((pkt[10] & 1) << 8) | pkt[11]
        return base * 300 + ext
    return None


def check(data: bytes) -> dict:
    packets = [data[i:i + 188] for i in range(0, len(data) - 187, 188)]
    result = {
        "packets": len(packets), "trailing_bytes": len(data) % 188,
        "bad_sync": sum(1 for p in packets if p[0] != 0x47),
        "pat": None, "pmt": None, "pids": {}, "cc_errors": {}, "duration_s": None,
        "ok": False, "problems": [],
    }
    counts, last_cc, cc_errors = {}, {}, {}
    pat_pmt_pid = None
    pmt = None
    pcr_first = pcr_last = None
    for pkt in packets:
        if pkt[0] != 0x47:
            continue
        pid = ts.ts_pid(pkt)
        counts[pid] = counts.get(pid, 0) + 1
        afc = (pkt[3] >> 4) & 3
        if pid != 0x1FFF and afc & 1:
            cc = pkt[3] & 0x0F
            if pid in last_cc and cc != last_cc[pid] and cc != (last_cc[pid] + 1) & 0x0F:
                cc_errors[pid] = cc_errors.get(pid, 0) + 1
            last_cc[pid] = cc
        if pid == 0 and pat_pmt_pid is None and pkt[1] & 0x40 and afc & 1:
            sec = pkt[5 + pkt[4]:]
            length = 3 + (((sec[1] & 0x0F) << 8) | sec[2])
            if sec[0] == 0 and length <= len(sec) and ts.crc32_mpeg(sec[:length]) == 0 and length >= 16:
                result["pat"] = {"program": (sec[8] << 8) | sec[9],
                                 "pmt_pid": ((sec[10] & 0x1F) << 8) | sec[11]}
                pat_pmt_pid = result["pat"]["pmt_pid"]
        if pmt is None and pid == ts.PMT_PID:
            pmt = ts.parse_pmt_packet(pkt)
        if pmt is not None and pid == pmt.pcr_pid:
            value = _pcr(pkt)
            if value is not None:
                pcr_first = value if pcr_first is None else pcr_first
                pcr_last = value
    if pmt is not None:
        result["pmt"] = {"program": pmt.program, "pcr_pid": pmt.pcr_pid,
                         "streams": [{"type": t, "pid": p} for t, p in pmt.streams]}
    if pcr_first is not None and pcr_last is not None and pcr_last > pcr_first:
        result["duration_s"] = round((pcr_last - pcr_first) / 27_000_000, 2)
    result["pids"] = {f"0x{k:04x}": v for k, v in sorted(counts.items(), key=lambda kv: -kv[1])}
    result["cc_errors"] = {f"0x{k:04x}": v for k, v in cc_errors.items()}

    problems = result["problems"]
    if not packets:
        problems.append("no packets")
    if result["trailing_bytes"]:
        problems.append(f"{result['trailing_bytes']} trailing bytes (truncated packet)")
    if result["bad_sync"]:
        problems.append(f"{result['bad_sync']} packets with a bad sync byte")
    if result["pat"] is None:
        problems.append("no valid PAT")
    if pmt is None:
        problems.append("no valid PMT")
    elif result["pat"] and result["pat"]["pmt_pid"] != ts.PMT_PID:
        problems.append("PAT does not point at the one-seg PMT PID")
    if pmt is not None:
        watched = {pid for _t, pid in pmt.streams} | {pmt.pcr_pid, ts.PMT_PID}
        gaps = {k: v for k, v in cc_errors.items() if k in watched or k == 0}
        if gaps:
            problems.append("continuity gaps: " + ", ".join(f"0x{k:04x}={v}" for k, v in gaps.items()))
    result["ok"] = not problems
    return result


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file", type=Path)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)
    res = check(args.file.read_bytes())
    if args.json:
        print(json.dumps(res, indent=2))
    else:
        print(f"{res['packets']} packets, {res['bad_sync']} bad sync, "
              f"{res['trailing_bytes']} trailing bytes")
        print(f"PAT: {res['pat']}")
        if res["pmt"]:
            print(f"PMT: program 0x{res['pmt']['program']:04x}, PCR PID "
                  f"0x{res['pmt']['pcr_pid']:04x}, streams "
                  + ", ".join(f"0x{s['pid']:04x}(type 0x{s['type']:02x})" for s in res["pmt"]["streams"]))
        else:
            print("PMT: none")
        print("top PIDs: " + ", ".join(f"{k}={v}" for k, v in list(res["pids"].items())[:8]))
        if res["duration_s"] is not None:
            print(f"duration from PCR: {res['duration_s']} s")
        print("RESULT: " + ("OK" if res["ok"] else "PROBLEMS: " + "; ".join(res["problems"])))
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
