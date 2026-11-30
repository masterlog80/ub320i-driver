#!/usr/bin/env python3
"""Validate decrypted/normalized UB320-i 188-byte MPEG-TS packets offline.

Input must be a raw concatenation of 188-byte transport packets. The optional
--normalize-c7 flag applies the vendor driver's documented sync-bit operation
(C7 -> 47) at each packet boundary. This tool never accesses USB hardware.
"""
from __future__ import annotations

import argparse
import collections
import json
import sys
from pathlib import Path

PACKET_SIZE = 188
SYNC = 0x47
VENDOR_SYNC = 0xC7


def mpeg_crc32(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if crc & 0x80000000 else (crc << 1) & 0xFFFFFFFF
    return crc


def _feed_sections(pid: int, chunk: bytes, buffers: dict[int, bytearray]):
    buf = buffers.setdefault(pid, bytearray())
    buf.extend(chunk)
    sections = []
    while len(buf) >= 3:
        if buf[0] == 0xFF:
            buf.clear()
            break
        total = 3 + (((buf[1] & 0x0F) << 8) | buf[2])
        if total < 4 or total > 4096:
            buf.clear()
            break
        if len(buf) < total:
            break
        sections.append(bytes(buf[:total]))
        del buf[:total]
    return sections


def _psi_payload(pid: int, payload: bytes, pusi: bool,
                 buffers: dict[int, bytearray]):
    if not payload:
        return []
    if pusi:
        pointer = payload[0]
        if pointer + 1 > len(payload):
            buffers.pop(pid, None)
            return []
        prefix = payload[1:1 + pointer]
        completed = []
        if pid in buffers and prefix:
            completed.extend(_feed_sections(pid, prefix, buffers))
        # A new payload-unit start supersedes any unfinished previous section.
        buffers.pop(pid, None)
        completed.extend(_feed_sections(pid, payload[1 + pointer:], buffers))
        return completed
    if pid not in buffers:
        return []
    return _feed_sections(pid, payload, buffers)


def _parse_pat(section: bytes):
    if len(section) < 12 or section[0] != 0x00 or mpeg_crc32(section) != 0:
        return None
    entries = []
    end = len(section) - 4
    pos = 8
    while pos + 4 <= end:
        program = (section[pos] << 8) | section[pos + 1]
        pid = ((section[pos + 2] & 0x1F) << 8) | section[pos + 3]
        if program:
            entries.append((program, pid))
        pos += 4
    if pos != end:
        return None
    return entries


def _parse_pmt(section: bytes):
    if len(section) < 16 or section[0] != 0x02 or mpeg_crc32(section) != 0:
        return None
    program = (section[3] << 8) | section[4]
    pcr_pid = ((section[8] & 0x1F) << 8) | section[9]
    program_info_length = ((section[10] & 0x0F) << 8) | section[11]
    pos = 12 + program_info_length
    end = len(section) - 4
    streams = []
    if pos > end:
        return None
    while pos + 5 <= end:
        stream_type = section[pos]
        elementary_pid = ((section[pos + 1] & 0x1F) << 8) | section[pos + 2]
        es_info_length = ((section[pos + 3] & 0x0F) << 8) | section[pos + 4]
        pos += 5 + es_info_length
        if pos > end:
            return None
        streams.append((stream_type, elementary_pid))
    if pos != end:
        return None
    return {"program": program, "pcr_pid": pcr_pid, "streams": streams}


def inspect_transport_stream(data: bytes, normalize_c7: bool = False):
    if len(data) % PACKET_SIZE:
        raise ValueError(f"input length {len(data)} is not a multiple of 188 bytes")
    packets = [bytearray(data[i:i + PACKET_SIZE])
               for i in range(0, len(data), PACKET_SIZE)]
    for index, packet in enumerate(packets):
        if normalize_c7 and packet[0] == VENDOR_SYNC:
            packet[0] = SYNC
        if packet[0] != SYNC:
            raise ValueError(f"invalid sync byte 0x{packet[0]:02x} at packet {index}")

    pid_counts = collections.Counter()
    afc_counts = collections.Counter()
    continuity_errors = []
    duplicate_packets = 0
    tei_packets = 0
    scrambled_packets = 0
    adaptation_errors = []
    pat_programs = {}
    pmt_sections = {}
    pes_starts = collections.Counter()
    psi_buffers: dict[int, bytearray] = {}
    continuity: dict[int, tuple[int, bytes]] = {}
    pat_sections = 0
    bad_psi_crc = 0

    for index, packet in enumerate(packets):
        b1, b2, b3 = packet[1], packet[2], packet[3]
        pid = ((b1 & 0x1F) << 8) | b2
        pusi = bool(b1 & 0x40)
        tei_packets += bool(b1 & 0x80)
        scrambling = (b3 >> 6) & 3
        scrambled_packets += bool(scrambling)
        afc = (b3 >> 4) & 3
        cc = b3 & 0x0F
        pid_counts[pid] += 1
        afc_counts[afc] += 1

        if afc == 0:
            adaptation_errors.append((index, pid, "reserved adaptation_control"))
            continue

        payload_offset = 4
        discontinuity = False
        if afc in (2, 3):
            adaptation_length = packet[4]
            maximum = 183 if afc == 2 else 182
            if (adaptation_length > maximum or
                    5 + adaptation_length > PACKET_SIZE or
                    (afc == 2 and adaptation_length != 183)):
                adaptation_errors.append((index, pid, f"adaptation length {adaptation_length}"))
                continue
            if adaptation_length:
                discontinuity = bool(packet[5] & 0x80)
            payload_offset = 5 + adaptation_length

        has_payload = afc in (1, 3) and payload_offset < PACKET_SIZE
        previous = continuity.get(pid)
        payload = bytes(packet[payload_offset:]) if has_payload else b""
        if discontinuity:
            continuity.pop(pid, None)
            previous = None
        if has_payload:
            if previous:
                previous_cc, previous_payload = previous
                expected = (previous_cc + 1) & 0x0F
                if cc == previous_cc and payload == previous_payload:
                    duplicate_packets += 1
                elif cc != expected:
                    continuity_errors.append((index, pid, previous_cc, cc, expected))
            continuity[pid] = (cc, payload)
        elif afc == 2 and previous and cc != previous[0]:
            continuity_errors.append((index, pid, previous[0], cc, previous[0]))

        if not has_payload:
            continue
        if pusi and payload.startswith(b"\x00\x00\x01"):
            pes_starts[pid] += 1

        if pid != 0 and pid not in pat_programs.values() and pid not in psi_buffers:
            continue
        for section in _psi_payload(pid, payload, pusi, psi_buffers):
            if not section:
                continue
            if mpeg_crc32(section) != 0:
                bad_psi_crc += 1
                continue
            if pid == 0 and section[0] == 0x00:
                parsed = _parse_pat(section)
                if parsed is not None:
                    pat_sections += 1
                    for program, pmt_pid in parsed:
                        pat_programs[program] = pmt_pid
            elif section[0] == 0x02:
                parsed = _parse_pmt(section)
                if parsed is not None:
                    pmt_sections[pid] = parsed

    return {
        "packets": len(packets),
        "tail_bytes": 0,
        "pid_counts": dict(pid_counts.most_common()),
        "adaptation_control": dict(sorted(afc_counts.items())),
        "tei_packets": tei_packets,
        "scrambled_packets": scrambled_packets,
        "adaptation_errors": adaptation_errors,
        "continuity_errors": continuity_errors,
        "duplicate_packets": duplicate_packets,
        "pat_sections": pat_sections,
        "pat_programs": pat_programs,
        "pmt_sections": pmt_sections,
        "pes_start_packets": dict(pes_starts),
        "bad_psi_crc": bad_psi_crc,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="decrypted 188-byte packet stream")
    parser.add_argument("--normalize-c7", action="store_true",
                        help="clear the vendor sync marker's high bit (C7 -> 47)")
    parser.add_argument("--json", action="store_true", help="emit machine-readable JSON")
    args = parser.parse_args()
    try:
        result = inspect_transport_stream(args.input.read_bytes(), args.normalize_c7)
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    if args.json:
        print(json.dumps(result, indent=2))
    else:
        print(f"188-byte TS packets: {result['packets']}")
        print(f"Distinct PIDs: {len(result['pid_counts'])}")
        print(f"TEI packets: {result['tei_packets']}")
        print(f"Scrambled packets: {result['scrambled_packets']}")
        print(f"Adaptation control: {result['adaptation_control']}")
        print(f"Adaptation errors: {len(result['adaptation_errors'])}")
        print(f"Continuity errors: {len(result['continuity_errors'])}")
        print(f"Exact duplicate packets: {result['duplicate_packets']}")
        print(f"Valid PAT sections: {result['pat_sections']}")
        print(f"PAT programs: {result['pat_programs']}")
        print(f"Valid PMT sections: {result['pmt_sections']}")
        print(f"PES start packets by PID: {result['pes_start_packets']}")
        print(f"Bad PSI CRC sections: {result['bad_psi_crc']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
