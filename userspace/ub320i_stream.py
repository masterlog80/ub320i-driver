#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Stream a one-seg channel from a UB320-i with no kernel DVB support.

Pure userspace (pyusb): uploads the firmware if the tuner is cold, runs the
captured startup, tunes a UHF channel, starts the stream, descrambles it and
writes a transport stream with a synthesized PAT that players can open.

  ub320i_stream.py --channel 24 --seconds 30 --out ch24.ts
  ub320i_stream.py --channel 24 --out -  | ffplay -
  ub320i_stream.py --channel 24 --out udp://127.0.0.1:5000
  ub320i_stream.py --channel 24 --dry-run      # print the requests, touch no USB

Stop the kernel driver first (systemctl stop ub320i-dvb && rmmod ub320i_fw) or
pass --detach. Exit codes: 0 ok, 2 usage, 3 startup failed, 4 no lock,
5 device gone, 6 stream start failed.
"""
from __future__ import annotations

import argparse
import os
import queue
import signal
import socket
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ub320i import protocol as p  # noqa: E402
from ub320i import ts  # noqa: E402


def log(msg: str) -> None:
    print(msg, file=sys.stderr, flush=True)


class Sink:
    """File, stdout or UDP (7 packets per datagram)."""

    def __init__(self, target: str):
        self.sock = None
        self.addr = None
        self.fh = None
        self.pending = bytearray()
        if target.startswith("udp://"):
            host, _, port = target[6:].rpartition(":")
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.addr = (host or "127.0.0.1", int(port))
        elif target == "-":
            self.fh = sys.stdout.buffer
        else:
            self.fh = open(target, "wb")
        self.packets = 0

    def write(self, pkt: bytes) -> None:
        self.packets += 1
        if self.sock is not None:
            self.pending += pkt
            if len(self.pending) >= 7 * ts.TS_SIZE:
                self.sock.sendto(bytes(self.pending), self.addr)
                self.pending.clear()
        else:
            self.fh.write(pkt)

    def close(self) -> None:
        if self.sock is not None:
            if self.pending:
                self.sock.sendto(bytes(self.pending), self.addr)
            self.sock.close()
        elif self.fh is not None and self.fh is not sys.stdout.buffer:
            self.fh.close()
        elif self.fh is not None:
            self.fh.flush()


def channel_from_args(args) -> int:
    if args.channel is not None:
        return args.channel
    for ch in range(p.CHANNEL_FIRST, p.CHANNEL_LAST + 1):
        if abs(p.channel_khz(ch) - args.freq_khz) <= 1000:
            return ch
    raise SystemExit(f"{args.freq_khz} kHz is not within 1 MHz of a UHF channel 13-68")


def parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sel = ap.add_mutually_exclusive_group(required=True)
    sel.add_argument("--channel", type=int, help="UHF channel 13-68")
    sel.add_argument("--freq-khz", type=int, help="channel centre in kHz (473000 + 6000*(ch-13))")
    ap.add_argument("--seconds", type=float, default=0, help="stop after N seconds (0 = until interrupted)")
    ap.add_argument("--out", default="oneseg.ts", help="file, '-' for stdout, or udp://host:port")
    ap.add_argument("--firmware", type=Path, help="firmware image (default firmware/ub320i.fw)")
    ap.add_argument("--detach", action="store_true", help="detach a bound kernel driver")
    ap.add_argument("--raw", action="store_true", help="write every descrambled packet; no PMT filtering or PAT")
    ap.add_argument("--lock-timeout", type=float, default=5.0)
    ap.add_argument("--startup-attempts", type=int, default=2)
    ap.add_argument("--dry-run", action="store_true", help="run the sequences against a fake device and print them")
    return ap


def dry_run(channel: int) -> int:
    dev = p.FakeDevice()

    def show(req):
        print(f"{req.name:28s} req=0x{req.request:02x} wValue=0x{req.value:04x} "
              f"wIndex=0x{req.index:04x} wLength={req.length}")
        return dev(req)

    def nap(seconds):
        print(f"{'':28s} (wait {seconds * 1000:.0f} ms)")

    print("== chip id + startup ==")
    p.drive(p.read_chip_id(), show, nap)
    p.drive(p.startup(), show, nap)
    print(f"== tune channel {channel} ==")
    p.drive(p.tune(channel), show, nap)
    p.drive(p.lock_status(), show, nap)
    print("== stream start (random parameters) ==")
    p.drive(p.stream_start(os.urandom(16)), show, nap,
            lambda name: print(f"{'':28s} [{name}]"))
    print("== stream stop ==")
    p.drive(p.stream_stop(), show, nap, lambda name: print(f"{'':28s} [{name}]"))
    return 0


def main(argv=None) -> int:
    args = parser().parse_args(argv)
    channel = channel_from_args(args)
    if not p.CHANNEL_FIRST <= channel <= p.CHANNEL_LAST:
        print(f"channel must be {p.CHANNEL_FIRST}-{p.CHANNEL_LAST}", file=sys.stderr)
        return 2
    if args.dry_run:
        return dry_run(channel)

    from ub320i.device import UsbDevice, ensure_warm  # needs pyusb

    ensure_warm(args.firmware, log=log)
    usb = UsbDevice(detach=args.detach, log=log)
    usb.open()
    stop = {"flag": False}
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.__setitem__("flag", True))

    sink = Sink(args.out)
    params = os.urandom(16)
    key = params[15]
    recorder = ts.Recorder(sink.write, on_pmt=lambda pmt: log(
        f"PMT: program 0x{pmt.program:04x}, PCR PID 0x{pmt.pcr_pid:04x}, "
        f"{len(pmt.streams)} elementary streams"))

    def on_record(record: bytes) -> None:
        pkt = ts.descramble(record, key)
        if args.raw:
            sink.write(pkt)
        else:
            recorder.feed(pkt)

    framer = ts.Framer(on_record)
    started = False
    code = 0

    def drive(seq, on_action=None):
        return p.drive(seq, usb.ctrl_in, time.sleep, on_action)

    def on_action(name: str) -> None:
        if name == "start_reader":
            usb.start_reader()
        elif name == "stop_reader":
            usb.stop_reader()

    try:
        chip = drive(p.read_chip_id())
        if chip != 0x11:
            log(f"unexpected chip id {chip!r} (expected 0x11)")
            return 3
        report = None
        for attempt in range(1, args.startup_attempts + 1):
            report = drive(p.startup())
            log(f"startup attempt {attempt}: {report}")
            if report["ok"]:
                break
            time.sleep(1.0)
        if not report or not report["ok"]:
            log("startup failed; replug the tuner or retry")
            return 3
        if not drive(p.tune(channel)):
            log("tuner writes were rejected")
            return 4
        deadline = time.time() + args.lock_timeout
        locked = False
        while time.time() < deadline and not stop["flag"]:
            if p.has_lock(drive(p.lock_status())):
                locked = True
                break
            time.sleep(0.1)
        if not locked:
            log(f"no lock on channel {channel}")
            return 4
        log(f"locked on channel {channel}; starting the stream")
        try:
            drive(p.stream_start(params), on_action)
        except p.StreamStartError as exc:
            log(f"stream start failed: {exc}")
            return 6
        started = True
        t_end = time.time() + args.seconds if args.seconds else None
        while not stop["flag"] and (t_end is None or time.time() < t_end):
            try:
                framer.push(usb.chunks.get(timeout=0.5))
            except queue.Empty:
                if usb.gone:
                    raise p.DeviceGone()
    except p.DeviceGone:
        log("the tuner disappeared")
        code = 5
    finally:
        if started and not usb.gone:
            try:
                drive(p.stream_stop(), on_action)
            except p.DeviceGone:
                pass
        usb.close()
        sink.close()
        log(f"bulk bytes {usb.bulk_bytes}, records {framer.records}, "
            f"resyncs {framer.resyncs}, discarded {framer.discarded}, "
            f"packets out {recorder.packets_out + recorder.pat_out if not args.raw else sink.packets} "
            f"(PAT {recorder.pat_out}, dropped {recorder.dropped})")
    return code


if __name__ == "__main__":
    sys.exit(main())
