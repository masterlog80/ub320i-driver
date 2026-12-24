#!/usr/bin/env python3
"""The tuner daemon (userspace/ub320i_daemon.py) over real sockets with a simulated device."""
from __future__ import annotations

import http.client
import json
import socket
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import userspace_sim as sim  # noqa: E402

sys.path.insert(0, str(ROOT / "userspace"))
import ub320i_tscheck as chk  # noqa: E402
from ub320i import protocol as p  # noqa: E402
from ub320i import ts  # noqa: E402
from ub320i.daemon import DaemonError, TunerDaemon, make_server  # noqa: E402

sim.SimDevice.mode = "ok"
sim.SimDevice.nolock_channels = {30}
sim.SimDevice.pace = 0.0


def quick_sleep(seconds):
    time.sleep(min(seconds, 0.002))


def start(usb=None, **kw):
    usb = usb or sim.SimDevice()
    daemon = TunerDaemon(usb, log=lambda m: None, sleep=quick_sleep,
                         lock_timeout=0.3, idle_timeout=0.6, status_interval=0.15, **kw)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    server = make_server(daemon, "127.0.0.1", port)
    import threading
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return usb, daemon, server, port


def get(port, path, timeout=8):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    conn.request("GET", path)
    return conn, conn.getresponse()


def get_json(port, path):
    conn, resp = get(port, path)
    body = resp.read()
    conn.close()
    return resp.status, json.loads(body)


def read_packets(resp, want, limit=10.0):
    buf = bytearray()
    end = time.time() + limit
    while len(buf) < want * 188 and time.time() < end:
        chunk = resp.read1(65536)
        if not chunk:
            break
        buf += chunk
    return bytes(buf)


def wait_for(cond, limit=6.0):
    end = time.time() + limit
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return False


# ===================== 1. startup happens once; idle/healthz/status ====================
usb, daemon, server, port = start()
daemon.init_device()
daemon.start_supervisor()
gpio_at_init = sum(1 for r in usb.requests if r.request == p.REQ_GPIO)
assert gpio_at_init == 5 and daemon.state == "idle"

conn, resp = get(port, "/healthz")
assert resp.status == 200 and resp.read() == b"idle\n"
conn.close()
status, st = get_json(port, "/status.json")
assert status == 200 and st["state"] == "idle" and st["http_clients"] == 0 and st["channel"] is None

# ===================== 2. probe: lock, no lock, bad input ==============================
status, res = get_json(port, "/probe?channel=22")
assert status == 200 and res == {"channel": 22, "locked": True, "quality": 100, "lock_raw": 0x0A}
status, res = get_json(port, "/probe?channel=30")           # a channel with no signal
assert status == 200 and res["locked"] is False and res["quality"] == 0
for bad in ("/probe?channel=99", "/probe?channel=12", "/probe?channel=abc", "/probe"):
    status, res = get_json(port, bad)
    assert status == 400 and "channel" in res["error"], (bad, status, res)
status, res = get_json(port, "/nope")
assert status == 404
status, res = get_json(port, "/stream.ts?channel=22&mode=bogus")
assert status == 400
assert usb.tuned_history[:2] == [22, 30]
assert sum(1 for r in usb.requests if r.request == p.REQ_GPIO) == gpio_at_init  # no re-init

# ===================== 3. no lock => 503 with a reason, and the tuner stays usable =====
status, res = get_json(port, "/stream.ts?channel=30")
assert status == 503 and res["error"] == "no lock on channel 30" and res["channel"] == 30
assert daemon.state == "idle"

# ===================== 4. streaming: two clients, full vs av, busy, content ============
sim.SimDevice.pace = 0.005                      # ~1.4 s of bulk data
c1, r1 = get(port, "/stream.ts?channel=22")
assert r1.status == 200 and r1.getheader("Content-Type") == "video/mp2t"
c2, r2 = get(port, "/stream.ts?channel=22&mode=av")
assert r2.status == 200

status, st = get_json(port, "/status.json")
assert st["state"] == "streaming" and st["channel"] == 22 and st["http_clients"] == 2
assert st["locked"] is True and st["quality"] == 100

status, res = get_json(port, "/stream.ts?channel=24")          # busy: other clients watch 22
assert status == 409 and res == {"error": "busy", "channel": 22}
status, res = get_json(port, "/probe?channel=24")
assert status == 409 and res["channel"] == 22
status, res = get_json(port, "/probe?channel=22")              # same channel: no retune
assert status == 200 and res["locked"] is True and usb.tuned_history.count(24) == 0

full = read_packets(r1, 6000)
av = read_packets(r2, 1500)
r1.close(); c1.close()
r2.close(); c2.close()
full = full[:len(full) - len(full) % 188]
av = av[:len(av) - len(av) % 188]
assert len(full) >= 4000 * 188 and len(av) >= 600 * 188, (len(full), len(av))

res_full = chk.check(full)
assert res_full["pat"] and res_full["pmt"] and not res_full["cc_errors"]
assert res_full["bad_sync"] == 0 and res_full["trailing_bytes"] == 0
si = {0x0010, 0x0011, 0x0014, 0x0024, 0x0027}
available = {ts.ts_pid(q) for q in sim.PLAIN} & si
assert available, "the capture slice has no SI tables to pass through"
seen_full = {int(k, 16) for k in res_full["pids"]}
assert seen_full & available, (sorted(map(hex, seen_full)), sorted(map(hex, available)))

res_av = chk.check(av)
seen_av = {int(k, 16) for k in res_av["pids"]}
pmt = res_av["pmt"]
allowed = {0, 0x1FC8, pmt["pcr_pid"]} | {s["pid"] for s in pmt["streams"]}
assert seen_av <= allowed and not (seen_av & si), (sorted(map(hex, seen_av)))
assert res_av["pat"] and not res_av["cc_errors"]

# ===================== 5. idle: the stream stops, any channel can be requested ========
assert wait_for(lambda: daemon.state == "idle")
assert sim.SimDevice.instances[-1].reader_stopped
status, res = get_json(port, "/probe?channel=24")
assert status == 200 and res["locked"] and usb.tuned_history[-1] == 24

c3, r3 = get(port, "/stream.ts?channel=24")                   # retune + second stream session
assert r3.status == 200
got = read_packets(r3, 300)
assert len(got) >= 300 * 188 and daemon.streams_started == 2
assert sum(1 for r in usb.requests if r.request == p.REQ_GPIO) == gpio_at_init   # still one init
blocks = sum(1 for r in usb.requests if r.request == p.REQ_PARAMETER and r.value != 0xFFFF)
assert blocks == 2 * 20, blocks                              # two complete 0x13 parameter blocks

# ===================== 5b. channel zap: hang up, ask for another channel at once =====
sim.SimDevice.pace = 0.05                       # slow data, as on real hardware
r3.close(); c3.close()
assert wait_for(lambda: daemon.state == "idle")
previous = 22
for channel in (22, 24, 22, 24):
    status, res = get_json(port, f"/probe?channel={channel}")
    assert status == 200, (status, res)
    cz, rz = get(port, f"/stream.ts?channel={channel}")
    assert rz.status == 200, (channel, rz.status, rz.read())
    assert read_packets(rz, 7)
    rz.close(); cz.close()                      # no pause before the next channel
sim.SimDevice.pace = 0.005

# ===================== 6. clients see EOF when the daemon shuts down ===================
daemon.shutdown()
end = time.time() + 6
while time.time() < end:
    if not r3.read1(65536):
        break
else:
    raise AssertionError("client never saw the end of the stream")
r3.close(); c3.close()
server.shutdown()
server.server_close()

# ===================== 7. device loss => fatal, 503 everywhere ==========================
usb2, daemon2, server2, port2 = start()
daemon2.init_device()
daemon2.start_supervisor()
usb2.gone = True
assert wait_for(daemon2.fatal.is_set)
conn, resp = get(port2, "/healthz")
assert resp.status == 503
conn.close()
status, res = get_json(port2, "/probe?channel=22")
assert status == 503 and "disappeared" in res["error"]
daemon2.shutdown()
server2.shutdown()
server2.server_close()

# ===================== 8. failed startup, then self-healing ================================
sim.SimDevice.mode = "badstartup"
usb3, daemon3, server3, port3 = start(startup_attempts=1)
try:
    daemon3.init_device()
except DaemonError as exc:
    assert exc.http_status == 503 and "startup failed" in exc.message
else:
    raise AssertionError("a failed startup must raise")
assert daemon3.state == "error"
conn, resp = get(port3, "/healthz")
assert resp.status == 503 and resp.read() == b"error\n"
conn.close()
sim.SimDevice.mode = "ok"                      # the next request re-runs the startup
status, res = get_json(port3, "/probe?channel=22")
assert status == 200 and res["locked"] is True and daemon3.state == "idle"
conn, resp = get(port3, "/healthz")
assert resp.status == 200
conn.close()
daemon3.shutdown()
server3.shutdown()
server3.server_close()

# ===================== 9. the launcher: serves, exits 5 when the tuner vanishes, 3 on bad startup =====
import importlib.util
import threading

sim.load_cli()                                  # injects the simulated ub320i.device
spec = importlib.util.spec_from_file_location("ub320i_daemon", ROOT / "userspace" / "ub320i_daemon.py")
launcher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(launcher)

sim.SimDevice.mode = "ok"
sim.SimDevice.instances.clear()
with socket.socket() as sock:
    sock.bind(("127.0.0.1", 0))
    lport = sock.getsockname()[1]
outcome = {}
t = threading.Thread(target=lambda: outcome.__setitem__("code", launcher.main(
    ["--http-port", str(lport), "--http-bind", "127.0.0.1", "--lock-timeout", "0.3"])))
t.start()


def healthy():
    try:
        conn, resp = get(lport, "/healthz", timeout=2)
        ok = resp.status == 200
        conn.close()
        return ok
    except OSError:
        return False


assert wait_for(healthy, 10), "the launcher never became healthy"
status, res = get_json(lport, "/probe?channel=22")
assert status == 200 and res["locked"] is True
sim.SimDevice.instances[-1].gone = True
t.join(timeout=15)
assert not t.is_alive() and outcome["code"] == 5, outcome

sim.SimDevice.mode = "badstartup"
assert launcher.main(["--http-port", "0", "--http-bind", "127.0.0.1", "--startup-attempts", "1"]) == 3
sim.SimDevice.mode = "ok"

sim.SimDevice.pace = 0.0
sim.SimDevice.nolock_channels = set()
print("userspace daemon: probe, per-channel lock, streaming to 2 clients (full + av), busy/retune, "
      "idle stop, EOF, device loss and self-healing startup: PASS")
