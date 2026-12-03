#!/usr/bin/env python3
"""The committed capture's raw stream is XOR-scrambled, not AES-encrypted.

Every payload byte (record bytes 4..187) is XORed with one session byte; for
the capture session that byte is 0x39, the value written to the last 0x13
parameter slot. Proof: with that key every single-packet PSI section validates
its CRC32 and every examined PES start is 00 00 01 E0/C0. A wrong key fails.
"""
from __future__ import annotations

import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KEY = 0x39
PSI_PIDS = (0x1FC8, 0x0010, 0x0011, 0x0014, 0x0024, 0x0027)


def bulk_stream(path: Path) -> bytes:
    data = path.read_bytes()
    pos = 0
    chunks = []
    while pos + 12 <= len(data):
        block_type, block_len = struct.unpack_from("<II", data, pos)
        if block_len < 12:
            break
        if block_type == 6:
            _i, _th, _tl, cap, _o = struct.unpack_from("<IIIII", data, pos + 8)
            pkt = data[pos + 28:pos + 28 + cap]
            if len(pkt) >= 27:
                hl, _irp, _st, _fn, info, _bus, dev, ep, xfer, _dl = (
                    struct.unpack_from("<HQIHBHHBBI", pkt, 0))
                if xfer == 3 and dev == 8 and ep == 0x81 and (info & 1) and len(pkt) > hl:
                    chunks.append(bytes(pkt[hl:]))
        pos += (block_len + 3) & ~3
    return b"".join(chunks)


def crc32_mpeg(buf: bytes) -> int:
    crc = 0xFFFFFFFF
    for byte in buf:
        crc ^= byte << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if crc & 0x80000000 \
                else (crc << 1) & 0xFFFFFFFF
    return crc


def descramble(record: bytes, key: int) -> bytes:
    return record[:4] + bytes(b ^ key for b in record[4:])


def single_packet_section(packet: bytes):
    """Return the section bytes if one PUSI packet holds a whole section."""
    afc = (packet[3] >> 4) & 3
    if not afc & 1:
        return None
    offset = 4 + (1 + packet[4] if afc & 2 else 0)
    if offset >= 188:
        return None
    start = offset + 1 + packet[offset]
    if start + 3 > 188:
        return None
    length = 3 + (((packet[start + 1] & 0x0F) << 8) | packet[start + 2])
    if start + length > 188 or length < 8:
        return None
    return packet[start:start + length]


raw = bulk_stream(ROOT / "capture" / "ub320i-full-session.pcapng")
records = [raw[i:i + 188] for i in range(0, len(raw) - 187, 188) if raw[i] == 0xC7]
assert len(records) > 10000, len(records)

def pid(r): return ((r[1] & 0x1F) << 8) | r[2]
def pusi(r): return (r[1] >> 6) & 1

examined = ok = wrong_key_ok = 0
for rec in records:
    if not pusi(rec) or pid(rec) not in PSI_PIDS:
        continue
    pkt = descramble(rec, KEY)
    section = single_packet_section(pkt)
    if section is None:
        continue
    examined += 1
    ok += crc32_mpeg(section) == 0
    bad = single_packet_section(descramble(rec, KEY ^ 0x01))
    wrong_key_ok += bad is not None and crc32_mpeg(bad) == 0

assert examined >= 300, examined
assert ok == examined, (ok, examined)       # 100% with the right key
assert wrong_key_ok == 0, wrong_key_ok      # and none with a wrong one

# PES starts on the two main services decode to start-code prefix + stream id.
starts = {}
for rec in records:
    if pusi(rec) and ((rec[3] >> 4) & 3) == 1 and pid(rec) in (0x0281, 0x0283):
        starts.setdefault(pid(rec), set()).add(descramble(rec, KEY)[4:8])
assert starts[0x0281] == {b"\x00\x00\x01\xe0"}, starts
assert starts[0x0283] == {b"\x00\x00\x01\xc0"}, starts

print(f"UB320-i capture XOR descrambling: PASS ({ok}/{examined} PSI CRCs valid, "
      f"wrong key 0, video/audio PES starts correct)")
