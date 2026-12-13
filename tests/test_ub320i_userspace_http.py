#!/usr/bin/env python3
"""The tool's HTTP front end over real sockets, with a paced simulated device."""
from __future__ import annotations

import http.client
import json
import socket
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import userspace_sim as sim  # noqa: E402

sys.path.insert(0, str(ROOT / "userspace"))
import ub320i_tscheck as chk  # noqa: E402

cli = sim.load_cli()

# --- Hub: fan-out and slow-client dropping ---------------------------------------------
hub = cli.Hub()
a, b = hub.subscribe(), hub.subscribe()
hub.publish(b"x" * 1316)
assert hub.clients == 2 and a.get_nowait() == b"x" * 1316 and b.get_nowait() == b"x" * 1316
for _ in range(1025):
    hub.publish(b"y")                       # nobody reads: queues fill up
assert a.slow and b.slow and hub.clients == 0
hub.publish(b"z")                           # publishing with no clients is a no-op

# --- end to end -------------------------------------------------------------------------------
with socket.socket() as s:
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]

sim.SimDevice.pace = 0.01                   # ~3 s of bulk data, so clients can join mid-stream
result = {}


def runner():
    result["code"] = sim.run_cli(cli, "--channel", "22", "--seconds", "4", "--out", "none",
                                 "--http-port", str(port), "--http-bind", "127.0.0.1",
                                 "--status-interval", "0.2")


thread = threading.Thread(target=runner)
thread.start()


def get(path, timeout=5):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    conn.request("GET", path)
    return conn, conn.getresponse()


# wait for healthz to turn 200 (stream running)
deadline = time.time() + 8
health = None
while time.time() < deadline:
    try:
        conn, resp = get("/healthz")
        health = resp.status
        body = resp.read()
        conn.close()
        if health == 200:
            break
    except (ConnectionRefusedError, OSError):
        pass
    time.sleep(0.05)
assert health == 200 and body == b"streaming\n", (health, body)

conn, resp = get("/status.json")
st = json.loads(resp.read())
conn.close()
assert resp.status == 200 and st["state"] == "streaming" and st["channel"] == 22
assert st["locked"] is True and st["quality"] == 100 and "http_clients" in st

# two simultaneous stream clients
streams = []
for _ in range(2):
    c, r = get("/stream.ts")
    assert r.status == 200 and r.getheader("Content-Type") == "video/mp2t"
    streams.append((c, r))


def read_n(resp, nbytes, limit=6.0):
    buf = bytearray()
    end = time.time() + limit
    while len(buf) < nbytes and time.time() < end:
        chunk = resp.read1(65536)
        if not chunk:
            break
        buf += chunk
    return bytes(buf)


got = [read_n(r, 300 * 188) for _c, r in streams]
assert all(len(g) >= 300 * 188 for g in got), [len(g) for g in got]

conn, resp = get("/status.json")
assert json.loads(resp.read())["http_clients"] == 2
conn.close()

# what a client receives is a sound TS: aligned sync, PAT + PMT present, no continuity gaps
for g in got:
    g = g[:len(g) - len(g) % 188]
    assert all(g[i] == 0x47 for i in range(0, len(g), 188))
    res = chk.check(g)
    assert res["pat"] and res["pmt"] and not res["cc_errors"] and res["bad_sync"] == 0, res

conn, resp = get("/nope")
assert resp.status == 404
conn.close()

# when the stream stops, clients see EOF and the server goes away
for _c, r in streams:
    end = time.time() + 12
    while time.time() < end:
        if not r.read1(65536):
            break
    else:
        raise AssertionError("client never saw the end of the stream")
thread.join(timeout=15)
assert not thread.is_alive() and result["code"] == 0
try:
    http.client.HTTPConnection("127.0.0.1", port, timeout=1).request("GET", "/healthz")
except (ConnectionRefusedError, OSError):
    pass
else:
    raise AssertionError("the HTTP server must be shut down after the run")

sim.SimDevice.pace = 0.0
print("userspace HTTP front end: stream to 2 clients, status, healthz, EOF and shutdown: PASS")
