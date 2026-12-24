# Userspace UB320-i stream tool (no kernel DVB support needed)

For hosts whose kernel has no DVB subsystem (for example an ARMbian 5.4 board):
everything runs in userspace over libusb, using the protocol facts established
with the in-kernel driver.

```sh
sudo apt install python3-usb                      # pyusb + libusb
sudo systemctl stop ub320i-dvb; sudo rmmod ub320i_fw   # only if the kernel driver is loaded
sudo python3 userspace/ub320i_stream.py --channel 24 --seconds 30 --out ch24.ts
sudo python3 userspace/ub320i_stream.py --channel 24 --out - | ffplay -
sudo python3 userspace/ub320i_stream.py --channel 24 --out udp://127.0.0.1:5000
python3 userspace/ub320i_stream.py --channel 24 --dry-run   # print the requests, no USB
```

`--detach` detaches a bound kernel driver instead of requiring it to be unloaded.
Exit codes: 0 ok, 2 usage, 3 startup failed, 4 no lock, 5 device gone, 6 stream
start failed.

## Tuner service (for a web UI, a proxy, Kodi, VLC): `ub320i_daemon.py`
Holds the USB device, runs the hardware startup **once**, then tunes and streams on
request, so clients can scan and switch channels without restarting anything:

| URL | |
| --- | --- |
| `/probe?channel=N` | tune and report `{channel, locked, quality, lock_raw}` (no stream); 400 for a bad channel |
| `/stream.ts?channel=N` | live TS with **every PID** (NIT/SDT/EIT/...) plus a synthesized PAT; `&mode=av` keeps only PAT/PMT/PCR/elementary streams. 503 `{"error": "no lock on channel N"}` without signal |
| `/status.json` | state (`init`/`idle`/`streaming`/`error`), channel, lock, quality, rates, streams, `http_clients` |
| `/healthz` | 200 while the tuner is ready (idle or streaming), else 503 |

One channel at a time: a request for a different channel while clients are watching
gets `409 {"error": "busy", "channel": N}` (after waiting 1 s for departing clients, so
changing channel by closing and reopening works); with no clients the stream stops after
`--idle-timeout` seconds (default 5) and any channel can be requested. If the startup
failed once, the next request re-runs it; if the tuner disappears the process exits
with code 5 (so a supervisor restarts it), 3 if startup keeps failing. A stream that delivers no
data for 10 s is closed (clients see EOF and can reconnect); 50 bulk read errors in a row count
as a lost tuner.

```sh
sudo python3 userspace/ub320i_daemon.py --http-port 8080
curl 'http://127.0.0.1:8080/probe?channel=24'
ffplay 'http://127.0.0.1:8080/stream.ts?channel=24'
```

## Single-channel HTTP mode (`ub320i_stream.py --http-port`)
For one fixed channel without the service:
`--http-port 8080` (optionally `--http-bind`, `--out none` for no file) serves:

| URL | |
| --- | --- |
| `/stream.ts` | live `video/mp2t`; many clients at once; a client that cannot keep up is dropped, and clients see EOF when the stream stops |
| `/status.json` | the status object below, plus `http_clients` |
| `/healthz` | `200 streaming` only while actually streaming and fresh (< 5 s); otherwise `503 <state>` |

```sh
python3 userspace/ub320i_stream.py --channel 24 --http-port 8080 --out none
ffplay http://127.0.0.1:8080/stream.ts
curl -s http://127.0.0.1:8080/status.json
```

## Container / K3S
`userspace/Dockerfile` builds an image that runs the tuner service (`ub320i_daemon.py`) (`docker build -f
userspace/Dockerfile -t ub320i-stream .` from the repo root); `userspace/k8s/ub320i-stream.yaml`
is an example Deployment + Service for the node that has the tuner (privileged with
`/dev/bus/usb`, `Recreate` strategy, `/healthz` probes so a vanished tuner or failed startup
restarts the pod). The kernel driver must not be loaded on that node. The image and
manifest have not been built or applied here.

## Status feed and recording check
`--status-json PATH [--status-interval 1]` keeps an atomically-written JSON file up
to date for a web UI or health check:

```json
{"state": "streaming", "error": null, "channel": 24, "uptime_s": 12.0,
 "locked": true, "lock_raw": 10, "quality": 100,
 "bulk_bytes": 280000, "bulk_bytes_per_s": 47000.0,
 "records": 1490, "resyncs": 0, "discarded": 0,
 "packets_out": 1505, "packets_per_s": 250.0, "pat_packets": 60, "dropped": 5,
 "program": 1448, "pcr_pid": 257,
 "streams": [{"type": 27, "pid": 385}, {"type": 15, "pid": 386}]}
```
`state` is `starting`, `tuning`, `streaming`, `no-lock`, `stopped` or `error` (with
`error` set). `quality` is 0-100 from the vendor driver's calibration tables (not
dB); it is 0 when not locked.

`python3 userspace/ub320i_tscheck.py recording.ts [--json]` verifies a recording
without ffmpeg: sync bytes, CRC-verified PAT and PMT, per-PID counts, continuity
gaps and the duration from the PCR. Exit code 0 means structurally sound.

## What it does
1. If the tuner is cold (`1738:5211`) it uploads the firmware with `load_firmware.py`.
2. Reads the chip id (`0x11`), runs the captured startup (GPIO pulse, capability
   probe, 19 `0xEE` writes, 8 gated tuner writes), retrying the whole startup once.
3. Tunes a UHF channel (13-68) and waits for the vendor lock predicate
   (`EE:32 & 0x0A == 0x0A`).
4. Starts the stream in the captured order: filter preparation, opaque `0x0A` and
   `0x12`, 20 `0x13` parameter writes with **random** values, bulk reader, channel
   start `0x06`, run bit, three `0x13 0xFFFF` arming writes.
5. Frames the 188-byte `0xC7` records, descrambles them (payload bytes 4..187 XOR the
   last session parameter), reads the one-seg PMT (PID `0x1fc8`), and writes the PMT,
   PCR and elementary-stream packets with a synthesized PAT, which players can open.
   `--raw` writes every descrambled packet instead.

On shutdown it sends the channel stop (`0x07`) and releases the interface.

## How it is verified
Without hardware (all in `make -C tests test`):
- `test_ub320i_userspace_protocol.py`: every request sequence is compared with the
  Windows capture (startup, the 56-channel tuner mapping, the 20 parameter slots,
  the stream start), plus retry, error and recovery behavior.
- `test_ub320i_userspace_ts.py`: the framer gives the kernel framer's result on the
  capture (18,856 records); the Python recorder is byte-identical to the C one.
- `test_ub320i_userspace_cli.py`: the full tool against a simulated device, ffprobe
  decoding the result, the status file and every exit code.
- `test_ub320i_userspace_daemon.py`: the service over real sockets: startup once, probe, per-channel
  lock, two clients (full and av), busy/retune, idle stop, EOF, device loss, self-healing startup and
  the launcher's exit codes.
- `test_ub320i_userspace_http.py`: the HTTP front end over real sockets with two
  simultaneous clients, status, healthz, slow-client dropping, EOF and shutdown.
- `test_ub320i_userspace_tscheck.py`: the checker passes clean data and flags both
  injected damage and the one real packet-loss event in the Windows capture.
- The signal-quality tables are compared with the kernel's C function for all 2,048
  inputs.

**Not yet verified on hardware.** The kernel driver is the verified reference
(startup, tuning, streaming, decode, and a cold-boot service). Two things the
userspace tool changes and that need a hardware run: it sends random parameter
bytes directly instead of AES-derived ones (the chip only sees the bytes, and a
random AP key was verified to work), and it reads bulk data from a single pyusb
thread instead of 8 outstanding URBs.
