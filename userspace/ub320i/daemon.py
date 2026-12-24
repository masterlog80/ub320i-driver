# SPDX-License-Identifier: GPL-2.0-or-later
"""Long-running UB320-i tuner service.

Holds the USB device, runs the hardware startup once, and then tunes and streams
on request over HTTP, so a client (for example oneseg-proxy) can scan channels and
watch them without restarting anything:

  GET /probe?channel=N        tune, report lock and quality (no stream)
  GET /stream.ts?channel=N    live MPEG-TS; &mode=av keeps only PMT/PCR/ES (default: everything)
  GET /status.json            state, channel, lock, quality, rates, streams, clients
  GET /healthz                200 when the tuner is ready (idle or streaming), else 503

One channel at a time: a request for a different channel while clients are watching
gets 409 {"error": "busy", "channel": N}. With no clients the stream stops after
``idle_timeout`` seconds and any channel can be requested.
"""
from __future__ import annotations

import json
import os
import queue
import select
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Optional
from urllib.parse import parse_qs, urlparse

from . import protocol as p
from . import ts
from .hub import Hub


HANDOVER_S = 1.0      # how long a retune waits for departing clients


class DaemonError(Exception):
    def __init__(self, http_status: int, message: str, **extra):
        super().__init__(message)
        self.http_status = http_status
        self.message = message
        self.extra = extra


class Busy(Exception):
    def __init__(self, channel: int):
        super().__init__(f"busy on channel {channel}")
        self.channel = channel


class TunerDaemon:
    def __init__(self, usb, log=print, sleep=time.sleep, startup_attempts: int = 3,
                 lock_timeout: float = 5.0, idle_timeout: float = 5.0,
                 status_interval: float = 1.0, stall_timeout: float = 10.0):
        self.usb = usb
        self.log = log
        self.sleep = sleep
        self.startup_attempts = startup_attempts
        self.lock_timeout = lock_timeout
        self.idle_timeout = idle_timeout
        self.status_interval = status_interval
        self.stall_timeout = stall_timeout
        self._last_data = 0.0

        self.hub = Hub()
        self.fatal = threading.Event()
        self._ctl = threading.RLock()
        self._stop_all = threading.Event()
        self._started = time.time()

        self.state = "init"          # init | idle | streaming | error
        self.error: Optional[str] = None
        self.channel: Optional[int] = None
        self.locked = False
        self.quality = 0
        self.lock_raw: Optional[int] = None
        self.streams_started = 0

        self._streaming = False
        self._pump: Optional[threading.Thread] = None
        self._supervisor: Optional[threading.Thread] = None
        self._framer: Optional[ts.Framer] = None
        self._recorder: Optional[ts.Recorder] = None
        self._key = 0
        self._pending = bytearray()
        self._idle_since: Optional[float] = None
        self._rate = (time.time(), 0, 0)
        self._rates = (0.0, 0.0)
        self._pids_av: set = {0}

    # ------------------------------------------------------------- plumbing
    def _drive(self, seq, on_action=None):
        try:
            return p.drive(seq, self.usb.ctrl_in, self.sleep, on_action)
        except p.DeviceGone:
            self._fatal("the tuner disappeared")
            raise DaemonError(503, "the tuner disappeared")

    def _on_action(self, name: str) -> None:
        if name == "start_reader":
            self.usb.start_reader()
        elif name == "stop_reader":
            self.usb.stop_reader()

    def _fatal(self, message: str) -> None:
        self.state, self.error = "error", message
        self.log(message)
        self.fatal.set()

    # --------------------------------------------------------------- startup
    def init_device(self) -> None:
        """Chip id + captured startup (retried); raises DaemonError on failure."""
        with self._ctl:
            self.state = "init"
            chip = self._drive(p.read_chip_id())
            if chip != 0x11:
                self.state, self.error = "error", f"unexpected chip id {chip!r}"
                raise DaemonError(503, self.error)
            for attempt in range(1, self.startup_attempts + 1):
                report = self._drive(p.startup())
                self.log(f"startup attempt {attempt}: {report}")
                if report["ok"]:
                    self.state, self.error = "idle", None
                    return
                self.sleep(1.0)
            self.state, self.error = "error", "startup failed; replug the tuner or restart"
            raise DaemonError(503, self.error)

    def _ensure_ready(self) -> None:
        if self.state in ("init", "error") and not self.fatal.is_set():
            self.init_device()          # self-heal after a failed start
        if self.fatal.is_set():
            raise DaemonError(503, self.error or "tuner unavailable")

    # ---------------------------------------------------------------- tuning
    def _check_channel(self, channel) -> int:
        try:
            channel = int(channel)
        except (TypeError, ValueError):
            raise DaemonError(400, "channel must be an integer")
        if not p.CHANNEL_FIRST <= channel <= p.CHANNEL_LAST:
            raise DaemonError(400, f"channel must be {p.CHANNEL_FIRST}-{p.CHANNEL_LAST}")
        return channel

    def _tune_wait_lock(self, channel: int, timeout: float) -> bool:
        if not self._drive(p.tune(channel)):
            raise DaemonError(503, "tuner writes were rejected")
        self.channel = channel
        deadline = time.time() + timeout
        locked = False
        while True:
            raw = self._drive(p.lock_status())
            self.lock_raw = raw
            if p.has_lock(raw):
                locked = True
                break
            if time.time() >= deadline:
                break
            self.sleep(0.1)
        self.locked, self.quality = locked, 0
        if locked:
            self.locked, self.quality, self.lock_raw = self._drive(p.quality())
        return locked

    def probe(self, channel, timeout: Optional[float] = None) -> dict:
        channel = self._check_channel(channel)
        with self._ctl:
            if self._streaming and channel == self.channel:
                return self._probe_result(channel)
            if self._streaming:
                self._release_stream()
            self._ensure_ready()
            self._tune_wait_lock(channel, self.lock_timeout if timeout is None else timeout)
            self.state = "idle"
            return self._probe_result(channel)

    def _probe_result(self, channel: int) -> dict:
        return {"channel": channel, "locked": self.locked, "quality": self.quality,
                "lock_raw": self.lock_raw}

    # ---------------------------------------------------------------- stream
    def _release_stream(self) -> None:
        """Stop the stream for a retune; Busy if someone is still watching.

        A client that just hung up is only noticed at the next data block, so
        allow a moment: channel zapping is "close, then ask for the next one".
        """
        deadline = time.time() + HANDOVER_S
        while self.hub.clients > 0:
            if time.time() >= deadline:
                raise Busy(self.channel)
            time.sleep(0.02)
        self._stop_stream()

    def subscribe(self, channel):
        """Start (or join) the stream on ``channel``; returns a client queue."""
        channel = self._check_channel(channel)
        with self._ctl:
            if self._streaming and channel != self.channel:
                self._release_stream()
            if not self._streaming:
                self._ensure_ready()
                if not self._tune_wait_lock(channel, self.lock_timeout):
                    self.state = "idle"
                    raise DaemonError(503, f"no lock on channel {channel}", channel=channel)
                self._start_stream(channel)
            q = self.hub.subscribe()
            self._idle_since = None
            return q

    def unsubscribe(self, q) -> None:
        self.hub.unsubscribe(q)

    def keep_pids(self) -> set:
        """PIDs for mode=av (PAT, PMT, PCR and the elementary streams)."""
        return set(self._pids_av)

    def _write_packet(self, pkt: bytes) -> None:
        self._pending += pkt
        if len(self._pending) >= 7 * ts.TS_SIZE:
            self.hub.publish(bytes(self._pending))
            self._pending.clear()

    def _on_pmt(self, pmt: ts.PmtInfo) -> None:
        self._pids_av = {0, ts.PMT_PID, pmt.pcr_pid, *pmt.es_pids}
        self.log(f"PMT: program 0x{pmt.program:04x}, PCR PID 0x{pmt.pcr_pid:04x}, "
                 f"{len(pmt.streams)} elementary streams")

    def _start_stream(self, channel: int) -> None:
        params = os.urandom(16)
        self._key = params[15]
        self._pending.clear()
        self._pids_av = {0}
        self._recorder = ts.Recorder(self._write_packet, on_pmt=self._on_pmt, keep_all=True)
        key = self._key
        recorder = self._recorder
        self._framer = ts.Framer(lambda rec: recorder.feed(ts.descramble(rec, key)))
        while True:                                 # drop stale bulk data from a previous run
            try:
                self.usb.chunks.get_nowait()
            except queue.Empty:
                break
        try:
            self._drive(p.stream_start(params), self._on_action)
        except p.StreamStartError as exc:
            self.usb.stop_reader()
            self.state, self.error = "error", f"stream start failed: {exc}"
            raise DaemonError(503, self.error)
        self._streaming = True
        self.state, self.error = "streaming", None
        self.streams_started += 1
        self._last_data = time.time()
        self._rate = (time.time(), 0, 0)
        self._pump = threading.Thread(target=self._pump_loop, daemon=True)
        self._pump.start()

    def _pump_loop(self) -> None:
        framer = self._framer
        while self._streaming:
            try:
                chunk = self.usb.chunks.get(timeout=0.5)
            except queue.Empty:
                if self.usb.gone:
                    self._fatal("the tuner disappeared")
                    return
                continue
            self._last_data = time.time()
            framer.push(chunk)

    def _stop_stream(self) -> None:
        if not self._streaming:
            return
        self._streaming = False
        if self._pump is not None:
            self._pump.join(timeout=2.0)
            self._pump = None
        try:
            if not self.usb.gone:
                self._drive(p.stream_stop(), self._on_action)
        except DaemonError:
            pass
        self.hub.close_all()
        if self.state == "streaming":
            self.state = "idle"
        self._idle_since = None

    # ------------------------------------------------------------ supervisor
    def start_supervisor(self) -> None:
        self._supervisor = threading.Thread(target=self._supervise, daemon=True)
        self._supervisor.start()

    def _supervise(self) -> None:
        while not self._stop_all.wait(self.status_interval):
            try:
                with self._ctl:
                    if self.usb.gone:
                        self._fatal("the tuner disappeared")
                        return
                    if self.state in ("idle", "streaming") and self.channel is not None:
                        self.locked, self.quality, self.lock_raw = self._drive(p.quality())
                    if self._streaming and time.time() - self._last_data > self.stall_timeout:
                        self.error = f"stream stalled: no data for {self.stall_timeout:g} s"
                        self.log(self.error)
                        self._stop_stream()         # clients get EOF and can reconnect
                    elif self._streaming:
                        if self.hub.clients == 0:
                            self._idle_since = self._idle_since or time.time()
                            if time.time() - self._idle_since >= self.idle_timeout:
                                self.log("no clients: stopping the stream")
                                self._stop_stream()
                        else:
                            self._idle_since = None
            except DaemonError:
                return

    def shutdown(self) -> None:
        self._stop_all.set()
        with self._ctl:
            self._stop_stream()

    # ---------------------------------------------------------------- status
    def status(self) -> dict:
        now = time.time()
        bulk = self.usb.bulk_bytes
        packets = self._recorder.packets_out + self._recorder.pat_out if self._recorder else 0
        t0, p0, b0 = self._rate
        dt = max(now - t0, 1e-6)
        if dt >= 0.5:
            self._rates = (round((packets - p0) / dt, 1), round((bulk - b0) / dt, 1))
            self._rate = (now, packets, bulk)
        pmt = self._recorder.pmt if self._recorder else None
        framer = self._framer
        return {
            "state": self.state, "error": self.error, "channel": self.channel,
            "locked": self.locked, "quality": self.quality, "lock_raw": self.lock_raw,
            "http_clients": self.hub.clients, "uptime_s": round(now - self._started, 1),
            "updated_at": round(now, 3), "streams_started": self.streams_started,
            "bulk_bytes": bulk, "bulk_bytes_per_s": self._rates[1],
            "packets_out": packets, "packets_per_s": self._rates[0],
            "records": framer.records if framer else 0,
            "resyncs": framer.resyncs if framer else 0,
            "discarded": framer.discarded if framer else 0,
            "program": pmt.program if pmt else None,
            "pcr_pid": pmt.pcr_pid if pmt else None,
            "streams": [{"type": t, "pid": pid} for t, pid in pmt.streams] if pmt else [],
        }


# ------------------------------------------------------------------- HTTP
def make_server(daemon: TunerDaemon, host: str, port: int) -> ThreadingHTTPServer:
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"

        def log_message(self, fmt, *args):
            pass

        def _json(self, code: int, obj) -> None:
            body = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def _fail(self, exc) -> None:
            if isinstance(exc, Busy):
                self._json(409, {"error": "busy", "channel": exc.channel})
            else:
                self._json(exc.http_status, dict({"error": exc.message}, **exc.extra))

        def do_GET(self):  # noqa: N802
            url = urlparse(self.path)
            query = parse_qs(url.query)
            channel = query.get("channel", [None])[0]
            try:
                if url.path == "/status.json":
                    self._json(200, daemon.status())
                elif url.path == "/healthz":
                    st = daemon.status()
                    good = st["state"] in ("idle", "streaming") and not daemon.fatal.is_set()
                    body = (st["state"] + "\n").encode()
                    self.send_response(200 if good else 503)
                    self.send_header("Content-Type", "text/plain")
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                elif url.path == "/probe":
                    self._json(200, daemon.probe(channel))
                elif url.path == "/stream.ts":
                    self._stream(channel, query.get("mode", ["full"])[0])
                else:
                    self._json(404, {"error": "not found"})
            except (Busy, DaemonError) as exc:
                self._fail(exc)

        def _client_closed(self) -> bool:
            """True if the client has hung up (detected without writing)."""
            try:
                readable, _, _ = select.select([self.connection], [], [], 0)
                if readable:
                    return self.connection.recv(1, socket.MSG_PEEK) == b""
            except (OSError, ValueError):
                return True
            return False

        def _stream(self, channel, mode: str) -> None:
            if mode not in ("full", "av"):
                raise DaemonError(400, "mode must be full or av")
            q = daemon.subscribe(channel)
            try:
                self.send_response(200)
                self.send_header("Content-Type", "video/mp2t")
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                while not q.slow:
                    try:
                        block = q.get(timeout=0.2)
                    except queue.Empty:
                        block = b""
                    if self._client_closed():
                        break
                    if block == b"":
                        continue
                    if block is None:
                        break
                    if mode == "av":
                        keep = daemon.keep_pids()
                        block = b"".join(block[i:i + ts.TS_SIZE]
                                         for i in range(0, len(block), ts.TS_SIZE)
                                         if ts.ts_pid(block[i:i + ts.TS_SIZE]) in keep)
                        if not block:
                            continue
                    self.wfile.write(block)
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                daemon.unsubscribe(q)

    server = ThreadingHTTPServer((host, port), Handler)
    server.daemon_threads = True
    return server
