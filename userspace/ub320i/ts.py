# SPDX-License-Identifier: GPL-2.0-or-later
"""Record framing, descrambling and one-seg TS helpers (pure Python).

Ports of kernel/ub320i_bulk_framer.h, the XOR descrambler
(docs/PAYLOAD-XOR-SCRAMBLING-2026-12-03.md) and tools/ub320i_ts_util.h. The
framer reproduces the kernel's behaviour exactly, including its 512-byte
working window, so both produce identical records from the same bytes.
"""
from __future__ import annotations

from typing import Callable, Iterable, List, Optional

TS_SIZE = 188
RECORD_SYNC = 0xC7
DUPLICATED_TAIL = 16
SYNC_CONFIRM = 3
SYNC_LOOKAHEAD = (SYNC_CONFIRM - 1) * TS_SIZE + 1
FRAMER_BUFFER = 512
PMT_PID = 0x1FC8
PAT_INTERVAL = 25


# ----------------------------------------------------------------------- CRC
def _make_table():
    table = []
    for i in range(256):
        crc = i << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if crc & 0x80000000 \
                else (crc << 1) & 0xFFFFFFFF
        table.append(crc)
    return table


_CRC = _make_table()


def crc32_mpeg(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC[(crc >> 24) ^ b]
    return crc


# -------------------------------------------------------------------- framer
class Framer:
    """Incremental 0xC7 record framer (same algorithm as the kernel's)."""

    def __init__(self, emit: Callable[[bytes], None]):
        self.emit = emit
        self.buf = bytearray()
        self.previous_tail: Optional[bytes] = None
        self.synchronized = False
        self.records = 0
        self.duplicated_tails = 0
        self.discarded = 0
        self.resyncs = 0

    def _find_sync(self) -> bool:
        buf = self.buf
        last = len(buf) - SYNC_LOOKAHEAD
        for off in range(last + 1):
            if (buf[off] == RECORD_SYNC and buf[off + TS_SIZE] == RECORD_SYNC
                    and buf[off + 2 * TS_SIZE] == RECORD_SYNC):
                if off:
                    del buf[:off]
                    self.discarded += off
                self.synchronized = True
                self.previous_tail = None
                return True
        if len(buf) > SYNC_LOOKAHEAD - 1:
            drop = len(buf) - (SYNC_LOOKAHEAD - 1)
            del buf[:drop]
            self.discarded += drop
        return False

    def _drain(self) -> None:
        buf = self.buf
        while True:
            if not self.synchronized:
                if len(buf) < SYNC_LOOKAHEAD or not self._find_sync():
                    return
                continue
            if not buf:
                return
            if buf[0] != RECORD_SYNC:
                if self.previous_tail is None:
                    self.synchronized = False
                    self.resyncs += 1
                    continue
                n = min(len(buf), DUPLICATED_TAIL)
                if bytes(buf[:n]) != self.previous_tail[:n]:
                    self.synchronized = False
                    self.previous_tail = None
                    self.resyncs += 1
                    continue
                if len(buf) < DUPLICATED_TAIL + 1:
                    return
                if buf[DUPLICATED_TAIL] == RECORD_SYNC:
                    del buf[:DUPLICATED_TAIL]
                    self.duplicated_tails += 1
                    continue
                self.synchronized = False
                self.previous_tail = None
                self.resyncs += 1
                continue
            if len(buf) < TS_SIZE:
                return
            record = bytes(buf[:TS_SIZE])
            self.previous_tail = record[-DUPLICATED_TAIL:]
            del buf[:TS_SIZE]
            self.records += 1
            self.emit(record)

    def push(self, data: bytes) -> None:
        view = memoryview(data)
        while len(view):
            take = min(FRAMER_BUFFER - len(self.buf), len(view))
            self.buf += view[:take]
            view = view[take:]
            self._drain()


# ----------------------------------------------------------------- descramble
def descramble(record: bytes, key: int) -> bytes:
    """Sync C7 -> 47; header bytes 1..3 plain; bytes 4..187 XOR key."""
    if key == 0:
        return b"\x47" + record[1:]
    return b"\x47" + record[1:4] + bytes(b ^ key for b in record[4:])


# ----------------------------------------------------------------- PMT / PAT
class PmtInfo:
    def __init__(self, program: int, pcr_pid: int, streams: List[tuple]):
        self.program = program
        self.pcr_pid = pcr_pid
        self.streams = streams  # [(stream_type, pid), ...]

    @property
    def es_pids(self) -> List[int]:
        return [pid for _t, pid in self.streams]


def ts_pid(pkt: bytes) -> int:
    return ((pkt[1] & 0x1F) << 8) | pkt[2]


def parse_pmt_packet(pkt: bytes) -> Optional[PmtInfo]:
    """A PMT carried whole in one payload-start packet with a valid CRC."""
    if pkt[0] != 0x47 or not pkt[1] & 0x40:
        return None
    afc = (pkt[3] >> 4) & 3
    if not afc & 1:
        return None
    off = 4
    if afc & 2:
        off += 1 + pkt[4]
        if off >= TS_SIZE:
            return None
    start = off + 1 + pkt[off]
    if start + 12 > TS_SIZE or pkt[start] != 0x02:
        return None
    slen = ((pkt[start + 1] & 0x0F) << 8) | pkt[start + 2]
    end = start + 3 + slen
    if slen < 13 or end > TS_SIZE or crc32_mpeg(pkt[start:end]) != 0:
        return None
    program = (pkt[start + 3] << 8) | pkt[start + 4]
    pcr_pid = ((pkt[start + 8] & 0x1F) << 8) | pkt[start + 9]
    info_len = ((pkt[start + 10] & 0x0F) << 8) | pkt[start + 11]
    i = start + 12 + info_len
    streams = []
    while i + 5 <= end - 4 and len(streams) < 16:
        es_info = ((pkt[i + 3] & 0x0F) << 8) | pkt[i + 4]
        streams.append((pkt[i], ((pkt[i + 1] & 0x1F) << 8) | pkt[i + 2]))
        i += 5 + es_info
    return PmtInfo(program, pcr_pid, streams)


def build_pat_packet(program: int, pmt_pid: int, tsid: int, cc: int) -> bytes:
    sec = bytearray(16)
    sec[0:12] = bytes([0x00, 0xB0, 13, tsid >> 8, tsid & 0xFF, 0xC1, 0, 0,
                       program >> 8, program & 0xFF,
                       0xE0 | ((pmt_pid >> 8) & 0x1F), pmt_pid & 0xFF])
    sec[12:16] = crc32_mpeg(bytes(sec[:12])).to_bytes(4, "big")
    pkt = bytearray(b"\xFF" * TS_SIZE)
    pkt[0:5] = bytes([0x47, 0x40, 0x00, 0x10 | (cc & 0x0F), 0x00])
    pkt[5:5 + 16] = sec
    return bytes(pkt)


class Recorder:
    """Pass PMT/PCR/ES packets through with a synthesized PAT, once the PMT is known."""

    def __init__(self, write: Callable[[bytes], None],
                 on_pmt: Optional[Callable[[PmtInfo], None]] = None,
                 keep_all: bool = False):
        self.write = write
        self.on_pmt = on_pmt
        self.keep_all = keep_all     # pass every PID (NIT/SDT/EIT...) after the PMT is known
        self.real_pat = False        # the chip sent its own PAT: stop synthesizing
        self.pmt: Optional[PmtInfo] = None
        self.keep: set = set()
        self.pat_cc = 0
        self.since_pat = 0
        self.packets_out = 0
        self.pat_out = 0
        self.dropped = 0

    def _emit_pat(self) -> None:
        if self.real_pat:
            return
        self.write(build_pat_packet(self.pmt.program, PMT_PID, 1, self.pat_cc))
        self.pat_cc = (self.pat_cc + 1) & 0x0F
        self.pat_out += 1
        self.since_pat = 0

    def _emit(self, pkt: bytes) -> None:
        self.write(pkt)
        self.packets_out += 1
        self.since_pat += 1

    def feed(self, pkt: bytes) -> None:
        if pkt[0] != 0x47:
            return
        pid = ts_pid(pkt)
        if pid == 0:
            # Never seen from this chip, but if it sends a PAT it is passed straight
            # through (before or after the PMT) and the synthesizer stays quiet.
            self.real_pat = True
            self._emit(pkt)
            return
        if self.pmt is None:
            info = parse_pmt_packet(pkt) if pid == PMT_PID else None
            if info is None:
                self.dropped += 1
                return
            self.pmt = info
            self.keep = {PMT_PID, info.pcr_pid, *info.es_pids}
            if self.on_pmt:
                self.on_pmt(info)
            self._emit_pat()
            self._emit(pkt)
            return
        if pid != 0 and not self.keep_all and pid not in self.keep:
            self.dropped += 1
            return
        if self.since_pat >= PAT_INTERVAL:
            self._emit_pat()
        self._emit(pkt)
