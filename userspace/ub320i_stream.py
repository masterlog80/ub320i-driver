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
import json
import os
import queue
import signal
import socket
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ub320i import protocol as p  # noqa: E402
from ub320i import ts  # noqa: E402


def log(msg: str) -> None:
    print(msg, file=sys.stderr, flush=True)


class Hub:
    """Fan-out of TS blocks to HTTP clients; a client that cannot keep up is dropped."""

    def __init__(self):
        self._lock = threading.Lock()
        self._clients: set = set()

    def subscribe(self) -> "queue.Queue[bytes]":
        q: "queue.Queue[bytes]" = queue.Queue(maxsize=1024)
        q.slow = False  # type: ignore[attr-defined]
        with self._lock:
            self._clients.add(q)
        return q

    def unsubscribe(self, q) -> None:
        with self._lock:
            self._clients.discard(q)

    def publish(self, block: bytes) -> None:
        with self._lock:
            clients = list(self._clients)
        for q in clients:
            try:
                q.put_nowait(block)
            except queue.Full:
                q.slow = True
                self.unsubscribe(q)

    @property
    def clients(self) -> int:
        with self._lock:
            return len(self._clients)


def start_http(host: str, port: int, hub: Hub, status: "StatusFile"):
    """GET /stream.ts (video/mp2t), /status.json, /healthz (200 only while streaming)."""

    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"

        def log_message(self, fmt, *args):  # keep stderr for the tool's own log
            pass

        def _reply(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):  # noqa: N802
            path = self.path.split("?", 1)[0]
            st = status.snapshot()
            if path == "/status.json":
                st = dict(st, http_clients=hub.clients)
                self._reply(200, json.dumps(st).encode(), "application/json")
            elif path == "/healthz":
                fresh = time.time() - st.get("updated_at", 0) < 5
                good = st.get("state") == "streaming" and fresh
                self._reply(200 if good else 503,
                            (st.get("state", "starting") + "\n").encode(), "text/plain")
            elif path == "/stream.ts":
                q = hub.subscribe()
                self.send_response(200)
                self.send_header("Content-Type", "video/mp2t")
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                try:
                    while not q.slow:
                        try:
                            block = q.get(timeout=1.0)
                        except queue.Empty:
                            if status.snapshot().get("state") in ("stopped", "error"):
                                break
                            continue
                        self.wfile.write(block)
                except (BrokenPipeError, ConnectionResetError):
                    pass
                finally:
                    hub.unsubscribe(q)
            else:
                self._reply(404, b"not found\n", "text/plain")

    server = ThreadingHTTPServer((host, port), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


class Sink:
    """File, stdout, UDP (7 packets per datagram), 'none', and an optional HTTP hub."""

    def __init__(self, target: str, hub: "Hub | None" = None):
        self.sock = None
        self.addr = None
        self.fh = None
        self.hub = hub
        self.pending = bytearray()
        self.hub_pending = bytearray()
        if target.startswith("udp://"):
            host, _, port = target[6:].rpartition(":")
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.addr = (host or "127.0.0.1", int(port))
        elif target == "-":
            self.fh = sys.stdout.buffer
        elif target == "none":
            pass
        else:
            self.fh = open(target, "wb")
        self.packets = 0

    def write(self, pkt: bytes) -> None:
        self.packets += 1
        if self.hub is not None:
            self.hub_pending += pkt
            if len(self.hub_pending) >= 7 * ts.TS_SIZE:
                self.hub.publish(bytes(self.hub_pending))
                self.hub_pending.clear()
        if self.sock is not None:
            self.pending += pkt
            if len(self.pending) >= 7 * ts.TS_SIZE:
                self.sock.sendto(bytes(self.pending), self.addr)
                self.pending.clear()
        elif self.fh is not None:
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


class Fail(Exception):
    def __init__(self, code: int, message: str):
        super().__init__(message)
        self.code = code
        self.message = message


class StatusFile:
    """Atomic JSON status for a web UI or health check (no-op without a path)."""

    def __init__(self, path, channel: int):
        self.path = path
        self.base = {"channel": channel}
        self.started = time.time()
        self.prev = (self.started, 0, 0)
        self.enabled = path is not None
        self._last: dict = {}
        self._lock = threading.Lock()

    def snapshot(self) -> dict:
        with self._lock:
            return dict(self._last)

    def write(self, state: str, error=None, **fields) -> None:
        now = time.time()
        data = dict(self.base, state=state, error=error,
                    uptime_s=round(now - self.started, 1),
                    updated_at=round(now, 3), **fields)
        with self._lock:
            self._last = data
        if self.path is None:
            return
        tmp = Path(str(self.path) + ".tmp")
        tmp.write_text(json.dumps(data))
        os.replace(tmp, self.path)

    def rates(self, packets: int, bulk: int):
        now = time.time()
        t0, p0, b0 = self.prev
        dt = max(now - t0, 1e-6)
        self.prev = (now, packets, bulk)
        return round((packets - p0) / dt, 1), round((bulk - b0) / dt, 1)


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
    ap.add_argument("--out", default="oneseg.ts", help="file, '-' for stdout, udp://host:port, or 'none'")
    ap.add_argument("--firmware", type=Path, help="firmware image (default firmware/ub320i.fw)")
    ap.add_argument("--detach", action="store_true", help="detach a bound kernel driver")
    ap.add_argument("--raw", action="store_true", help="write every descrambled packet; no PMT filtering or PAT")
    ap.add_argument("--lock-timeout", type=float, default=5.0)
    ap.add_argument("--startup-attempts", type=int, default=2)
    ap.add_argument("--http-port", type=int, help="serve /stream.ts, /status.json and /healthz on this port (0 = any free port)")
    ap.add_argument("--http-bind", default="0.0.0.0", help="address for --http-port (default 0.0.0.0)")
    ap.add_argument("--status-json", type=Path, help="write a JSON status file (state, lock, quality, rates) for a UI/health check")
    ap.add_argument("--status-interval", type=float, default=1.0, help="seconds between status updates (default 1)")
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

    status = StatusFile(args.status_json, channel)
    hub = Hub() if args.http_port is not None else None
    http = None
    status.enabled = status.enabled or hub is not None
    status.write("starting")
    if hub is not None:
        http = start_http(args.http_bind, args.http_port, hub, status)
        log(f"http: listening on {args.http_bind}:{http.server_address[1]}")
    ensure_warm(args.firmware, log=log)
    usb = UsbDevice(detach=args.detach, log=log)
    usb.open()
    stop = {"flag": False}
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            signal.signal(sig, lambda *_: stop.__setitem__("flag", True))
        except ValueError:
            pass  # not the main thread (embedded use): the caller handles signals

    sink = Sink(args.out, hub)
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
    error = None
    last = {"locked": False, "quality": 0, "lock_raw": None}

    def drive(seq, on_action=None):
        return p.drive(seq, usb.ctrl_in, time.sleep, on_action)

    def on_action(name: str) -> None:
        if name == "start_reader":
            usb.start_reader()
        elif name == "stop_reader":
            usb.stop_reader()

    def packets_out() -> int:
        return sink.packets

    def snapshot(state: str, err=None) -> None:
        pmt = recorder.pmt
        pps, bps = status.rates(packets_out(), usb.bulk_bytes)
        status.write(
            state, err, locked=last["locked"], quality=last["quality"],
            lock_raw=last["lock_raw"], bulk_bytes=usb.bulk_bytes,
            bulk_bytes_per_s=bps, records=framer.records, resyncs=framer.resyncs,
            discarded=framer.discarded, packets_out=packets_out(),
            packets_per_s=pps, pat_packets=recorder.pat_out,
            dropped=recorder.dropped,
            program=pmt.program if pmt else None,
            pcr_pid=pmt.pcr_pid if pmt else None,
            streams=[{"type": t, "pid": pid} for t, pid in pmt.streams] if pmt else [])

    try:
        chip = drive(p.read_chip_id())
        if chip != 0x11:
            raise Fail(3, f"unexpected chip id {chip!r} (expected 0x11)")
        report = None
        for attempt in range(1, args.startup_attempts + 1):
            report = drive(p.startup())
            log(f"startup attempt {attempt}: {report}")
            if report["ok"]:
                break
            time.sleep(1.0)
        if not report or not report["ok"]:
            raise Fail(3, "startup failed; replug the tuner or retry")
        status.write("tuning")
        if not drive(p.tune(channel)):
            raise Fail(4, "tuner writes were rejected")
        deadline = time.time() + args.lock_timeout
        locked = False
        while time.time() < deadline and not stop["flag"]:
            raw = drive(p.lock_status())
            last["lock_raw"] = raw
            if p.has_lock(raw):
                locked = True
                last["locked"] = True
                break
            time.sleep(0.1)
        if not locked:
            raise Fail(4, f"no lock on channel {channel}")
        log(f"locked on channel {channel}; starting the stream")
        if status.enabled:  # so the very first "streaming" status already has a quality
            last["locked"], last["quality"], last["lock_raw"] = drive(p.quality())
        try:
            drive(p.stream_start(params), on_action)
        except p.StreamStartError as exc:
            raise Fail(6, f"stream start failed: {exc}") from exc
        started = True
        snapshot("streaming")
        t_end = time.time() + args.seconds if args.seconds else None
        next_status = time.time() + args.status_interval
        while not stop["flag"] and (t_end is None or time.time() < t_end):
            try:
                framer.push(usb.chunks.get(timeout=0.5))
            except queue.Empty:
                if usb.gone:
                    raise p.DeviceGone()
            if time.time() >= next_status:
                if status.enabled:
                    last["locked"], last["quality"], last["lock_raw"] = drive(p.quality())
                snapshot("streaming" if last["locked"] else "no-lock")
                next_status = time.time() + args.status_interval
    except Fail as exc:
        code, error = exc.code, exc.message
        log(error)
    except p.DeviceGone:
        code, error = 5, "the tuner disappeared"
        log(error)
    finally:
        if started and not usb.gone:
            try:
                drive(p.stream_stop(), on_action)
            except p.DeviceGone:
                pass
        usb.close()
        sink.close()
        snapshot("error" if code else "stopped", error)
        if http is not None:
            time.sleep(0.3)  # let streaming clients see the final state and finish
            http.shutdown()
            http.server_close()
        log(f"bulk bytes {usb.bulk_bytes}, records {framer.records}, "
            f"resyncs {framer.resyncs}, discarded {framer.discarded}, "
            f"packets out {recorder.packets_out + recorder.pat_out if not args.raw else sink.packets} "
            f"(PAT {recorder.pat_out}, dropped {recorder.dropped})")
    return code


if __name__ == "__main__":
    sys.exit(main())
