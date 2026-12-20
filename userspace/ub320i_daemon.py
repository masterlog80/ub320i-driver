#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""UB320-i tuner service: initialise the stick once, then tune/stream over HTTP.

  ub320i_daemon.py --http-port 8080
  curl 'http://host:8080/probe?channel=24'            # lock + quality, no stream
  ffplay 'http://host:8080/stream.ts?channel=24'      # live TS (&mode=av: PMT/PCR/ES only)
  curl http://host:8080/status.json ; curl http://host:8080/healthz

See ub320i/daemon.py for the API. Exit codes: 0 ok, 3 startup failed, 5 tuner gone.
Stop the kernel driver first (or pass --detach).
"""
from __future__ import annotations

import argparse
import signal
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ub320i.daemon import DaemonError, TunerDaemon, make_server  # noqa: E402


def log(msg: str) -> None:
    print(msg, file=sys.stderr, flush=True)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--http-port", type=int, default=8080)
    ap.add_argument("--http-bind", default="0.0.0.0")
    ap.add_argument("--firmware", type=Path)
    ap.add_argument("--detach", action="store_true", help="detach a bound kernel driver")
    ap.add_argument("--lock-timeout", type=float, default=5.0)
    ap.add_argument("--idle-timeout", type=float, default=5.0,
                    help="seconds without clients before the stream stops")
    ap.add_argument("--startup-attempts", type=int, default=3)
    args = ap.parse_args(argv)

    from ub320i.device import UsbDevice, ensure_warm  # needs pyusb

    ensure_warm(args.firmware, log=log)
    usb = UsbDevice(detach=args.detach, log=log)
    usb.open()
    daemon = TunerDaemon(usb, log=log, startup_attempts=args.startup_attempts,
                         lock_timeout=args.lock_timeout, idle_timeout=args.idle_timeout)
    stop = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            signal.signal(sig, lambda *_: stop.set())
        except ValueError:
            pass
    server = None
    code = 0
    try:
        daemon.init_device()
        daemon.start_supervisor()
        server = make_server(daemon, args.http_bind, args.http_port)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        log(f"ready: http://{args.http_bind}:{server.server_address[1]}/ "
            "(probe, stream.ts, status.json, healthz)")
        while not stop.is_set() and not daemon.fatal.is_set():
            time.sleep(0.2)
        if daemon.fatal.is_set():
            code = 5
    except DaemonError as exc:
        log(exc.message)
        code = 3
    finally:
        daemon.shutdown()
        if server is not None:
            server.shutdown()
            server.server_close()
        usb.close()
    return code


if __name__ == "__main__":
    sys.exit(main())
