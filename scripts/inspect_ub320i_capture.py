#!/usr/bin/env python3
"""Inspect the UB320-i USBPcap capture and reconstruct endpoint 0x81 payload.

This is an offline, read-only PCAPNG parser. It sends no USB commands.
It recognizes the vendor driver's 188-byte 0xC7 packet-sync format and
identifies short insertions that interrupt that sync cadence. It does NOT
decrypt the stream: the packet AES context is dynamically derived from
configuration/property data that is not present in the USBPcap file.

The optional aligned output is a diagnostic candidate, not a claim that the
result is a fully valid MPEG-TS recording.
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import struct
import sys
from pathlib import Path

USBPCAP_BULK_FUNCTION = 0x0009
DEVICE_ADDRESS = 8
ENDPOINT = 0x81
TRANSFER_BULK = 0x03
PACKET_SIZE = 188
SYNC = 0xC7


def parse_pcapng(path: Path):
    data = path.read_bytes()
    pos = 0
    endian = "<"
    blocks = 0
    completions = []
    while pos + 12 <= len(data):
        block_type_bytes = data[pos:pos + 4]
        if block_type_bytes == b"\x0a\x0d\x0d\x0a":
            if pos + 12 > len(data):
                raise ValueError("truncated Section Header Block")
            bom = data[pos + 8:pos + 12]
            if bom == b"\x4d\x3c\x2b\x1a":
                endian = "<"
            elif bom == b"\x1a\x2b\x3c\x4d":
                endian = ">"
            else:
                raise ValueError("invalid PCAPNG byte-order magic")
        block_type, total_len = struct.unpack_from(endian + "II", data, pos)
        if total_len < 12 or pos + total_len > len(data) or total_len % 4:
            raise ValueError(f"invalid PCAPNG block length at file offset 0x{pos:x}")
        if struct.unpack_from(endian + "I", data, pos + total_len - 4)[0] != total_len:
            raise ValueError(f"PCAPNG trailing block length mismatch at 0x{pos:x}")
        blocks += 1
        if block_type == 6:  # Enhanced Packet Block
            if total_len < 32:
                raise ValueError("truncated Enhanced Packet Block")
            _, _, _, cap_len, _ = struct.unpack_from(endian + "IIIII", data, pos + 8)
            frame_start = pos + 28
            frame_end = frame_start + cap_len
            if frame_end > pos + total_len - 4:
                raise ValueError("EPB captured length exceeds block")
            frame = data[frame_start:frame_end]
            if len(frame) >= 27:
                hdr_len = struct.unpack_from("<H", frame, 0)[0]
                if 27 <= hdr_len <= len(frame):
                    irp = struct.unpack_from("<Q", frame, 2)[0]
                    status = struct.unpack_from("<I", frame, 10)[0]
                    function = struct.unpack_from("<H", frame, 14)[0]
                    info = frame[16]
                    dev = struct.unpack_from("<H", frame, 19)[0]
                    endpoint = frame[21]
                    transfer = frame[22]
                    data_len = struct.unpack_from("<I", frame, 23)[0]
                    payload = frame[hdr_len:]
                    if (
                        dev == DEVICE_ADDRESS
                        and function == USBPCAP_BULK_FUNCTION
                        and info == 1
                        and endpoint == ENDPOINT
                        and transfer == TRANSFER_BULK
                    ):
                        if len(payload) != data_len:
                            raise ValueError(
                                f"bulk completion length mismatch: header={data_len}, "
                                f"captured={len(payload)}"
                            )
                        completions.append({
                            "irp": irp, "status": status, "payload": payload,
                            "data_len": data_len, "file_offset": pos,
                        })
        pos += total_len
    return blocks, completions


def find_single_sync_gap(raw: bytes):
    """Detect one short insertion between two runs of 188-byte C7 frames."""
    run = 0
    while run * PACKET_SIZE < len(raw) and raw[run * PACKET_SIZE] == SYNC:
        run += 1
    expected = run * PACKET_SIZE
    if expected >= len(raw):
        raise ValueError("no sync break detected; this checker expects a 0xC7 sync run")
    candidates = []
    for delta in range(1, 33):
        candidate = expected + delta
        if candidate + 7 * PACKET_SIZE >= len(raw):
            continue
        if raw[candidate] == SYNC and all(
            raw[candidate + i * PACKET_SIZE] == SYNC for i in range(1, 8)
        ):
            candidates.append((candidate, delta))
    if len(candidates) != 1:
        raise ValueError(
            f"sync break at {expected}, but expected one unique 1..32-byte "
            f"re-alignment candidate; found {len(candidates)}"
        )
    candidate, delta = candidates[0]
    return expected, candidate, delta, run


def inspect_packets(data: bytes):
    full = len(data) // PACKET_SIZE
    packets = [data[i * PACKET_SIZE:(i + 1) * PACKET_SIZE] for i in range(full)]
    sync_counts = collections.Counter(p[0] for p in packets)
    normalized = [bytes([p[0] & 0x7F]) + p[1:] for p in packets]
    afc_counts = collections.Counter((p[3] >> 4) & 3 for p in normalized)
    tei = sum(bool(p[1] & 0x80) for p in normalized)
    pusi = sum(bool(p[1] & 0x40) for p in normalized)
    pids = collections.Counter(((p[1] & 0x1F) << 8) | p[2] for p in normalized)
    bad_adaptation = []
    for i, p in enumerate(normalized):
        afc = (p[3] >> 4) & 3
        if afc == 2 and p[4] > 183:
            bad_adaptation.append((i, afc, p[4]))
        elif afc == 3 and p[4] > 182:
            bad_adaptation.append((i, afc, p[4]))
    return {
        "full_packets": full,
        "tail_bytes": len(data) - full * PACKET_SIZE,
        "sync_counts": sync_counts,
        "afc_counts": afc_counts,
        "tei": tei,
        "pusi": pusi,
        "pid_counts": pids,
        "bad_adaptation": bad_adaptation,
        "pat_pid0_packets": pids.get(0, 0),
        "pes_start_markers": sum(
            b"\x00\x00\x01" in p[4:] for p in normalized
        ),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("pcapng", type=Path, help="original USBPcap PCAPNG")
    ap.add_argument("--output-dir", type=Path, default=Path("."),
                    help="directory for raw and aligned diagnostic outputs")
    args = ap.parse_args()
    try:
        blocks, completions = parse_pcapng(args.pcapng)
        nonempty = [c for c in completions if c["payload"]]
        raw = b"".join(c["payload"] for c in nonempty)
        gap_start, next_sync, gap_size, run = find_single_sync_gap(raw)
        aligned = raw[:gap_start] + raw[next_sync:]
        stats = inspect_packets(aligned)
        args.output_dir.mkdir(parents=True, exist_ok=True)
        raw_path = args.output_dir / "ub320i-endpoint81-raw.bin"
        aligned_path = args.output_dir / "ub320i-endpoint81-c7-aligned.bin"
        raw_path.write_bytes(raw)
        # Diagnostic only: omit the observed interruption and normalize C7 sync.
        diag = bytearray(aligned)
        for i in range(stats["full_packets"]):
            diag[i * PACKET_SIZE] &= 0x7F
        aligned_path.write_bytes(diag)
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    print(f"PCAPNG blocks: {blocks}")
    print(f"Endpoint 0x81 bulk-IN completions: {len(completions)}")
    print(f"Nonempty completions: {len(nonempty)}")
    print(f"Completion lengths: {dict(collections.Counter(c['data_len'] for c in completions))}")
    print(f"Completion statuses: {dict(collections.Counter(c['status'] for c in completions))}")
    print(f"Raw payload bytes: {len(raw)}")
    print(f"Raw SHA-256: {hashlib.sha256(raw).hexdigest()}")
    print(f"188-byte C7 run before discontinuity: {run} packets")
    print(f"Discontinuity: raw offset {gap_start}, length {gap_size} bytes")
    owning = 0
    cursor = 0
    for c in nonempty:
        n = len(c["payload"])
        if cursor <= gap_start < cursor + n:
            owning = c["data_len"]
            local = gap_start - cursor
            print(f"Discontinuity completion: length {owning}, local offset {local}")
            break
        cursor += n
    print(f"Next aligned C7 sync: raw offset {next_sync}")
    print(f"Aligned bytes: {len(aligned)}")
    print(f"188-byte candidate packets: {stats['full_packets']}")
    print(f"Trailing partial bytes: {stats['tail_bytes']}")
    print(f"Candidate sync markers: {dict(stats['sync_counts'])}")
    print(f"Normalized TS-header AFC counts: {dict(stats['afc_counts'])}")
    print(f"TEI set: {stats['tei']}; PUSI set: {stats['pusi']}")
    print(f"PID 0 packets: {stats['pat_pid0_packets']}")
    print(f"Adaptation length violations: {len(stats['bad_adaptation'])}")
    print(f"PES start-code byte sequences found: {stats['pes_start_markers']}")
    print(f"Most common PIDs: {stats['pid_counts'].most_common(12)}")
    print(f"Raw output: {raw_path}")
    print(f"Aligned/normalized diagnostic output: {aligned_path}")
    print("NOTE: sync alignment and header counts do not validate a complete MPEG-TS.")
    print("NOTE: packet AES context is dynamic and is not reconstructed by this tool.")
    print("No USB device was accessed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
