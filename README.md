# UB320-i Linux driver (ワンセグ / 1seg TV tuner)

Linux support for the **KWorld PlusTV KW-UB320-i** USB ISDB-T tuner (ASICEN ASV5211).
USB ID `1738:5211` before the firmware is loaded, `1b80:b320` after.

There are two drivers. Pick by whether your kernel has DVB support:

```sh
grep CONFIG_MEDIA_DIGITAL_TV_SUPPORT /boot/config-$(uname -r)   # =y means DVB support
```

| | A. Kernel module | B. Userspace (Python) |
| --- | --- | --- |
| For | Kernels with DVB | Any kernel, Docker, K3s |
| You get | `/dev/dvb/adapter0` | MPEG-TS over HTTP |
| Tested on hardware | Ubuntu 24.04, kernel 6.8, VM with USB passthrough | ARMbian 5.4 board: single-channel tool |

Not yet tested on hardware: the tuner service in B, and full-stream capture (`dvbv5-zap -P`) in A.

Use one at a time: only one driver can hold the tuner.

## A. Kernel module

```sh
sudo apt install build-essential git linux-headers-$(uname -r) \
    linux-modules-extra-$(uname -r) keyutils dvb-tools
git clone https://github.com/masterlog80/ub320i-driver.git
cd ub320i-driver
sudo make install-service      # builds and installs the module, firmware and service
```

Unplug and replug the tuner, then check:

```sh
systemctl status ub320i-dvb
ls /dev/dvb/adapter0
```

Record 30 seconds of channel 24:

```sh
sudo ub320i_capture 24 30 ch24.ts
```

Notes:
- Rebuild (`sudo make install-service`) after a kernel update.
- The module is unsigned, so Secure Boot must be off or you must sign it.
- If it fails: `journalctl -u ub320i-dvb -b` and `dmesg | grep -i ub320i`.

## B. Userspace driver

If the kernel module is installed, stop it first:
`sudo systemctl stop ub320i-dvb; sudo rmmod ub320i_fw`

### Run directly

```sh
sudo apt install python3-usb git
git clone https://github.com/masterlog80/ub320i-driver.git
cd ub320i-driver
sudo python3 userspace/ub320i_daemon.py --http-port 8080
```

### Or run in Docker

```sh
docker build -f userspace/Dockerfile -t ub320i-stream .
docker run -d --restart unless-stopped --privileged \
    -v /dev/bus/usb:/dev/bus/usb -p 8080:8080 ub320i-stream
```

### Use it

```sh
curl 'http://HOST:8080/probe?channel=24'                           # lock and signal quality
ffplay 'http://HOST:8080/stream.ts?channel=24'                     # watch (VLC works too)
curl -m 60 -o rec.ts 'http://HOST:8080/stream.ts?channel=24'       # record 60 s
curl http://HOST:8080/status.json
```

Changing channel is just asking for another `channel=`. The tuner receives one channel at a time.
The service has no authentication: keep it on a trusted network.

API details and a K3s example: [userspace/README.md](userspace/README.md).
For a web UI with channel scan, programme guide and recording, see `oneseg-proxy`.

## Channels

Japanese UHF channels 13 to 62. Which ones work depends on where you are: probe them and
keep those that report `"locked": true`. Frequency in Hz = `473142857 + 6000000 × (channel − 13)`.

## How the driver works

1. Upload [the firmware](firmware/ub320i.fw) to the cold device; it re-enumerates.
2. Run the startup sequence (GPIO, demodulator and tuner registers).
3. Tune, then wait for lock.
4. Send the stream parameters, start the channel, then send the three `0x13` "arm" writes.
5. Read 188-byte records from the bulk endpoint; XOR bytes 4–187 with the last parameter.
6. The chip sends no PAT, so the driver adds one.

The evidence for each step is in [docs/](docs/), starting with
[the capture analysis](docs/USBPCAP-ANALYSIS-2026-11-29.md) and
[the scrambling analysis](docs/PAYLOAD-XOR-SCRAMBLING-2026-12-03.md). Development notes are in
[kernel/README.md](kernel/README.md).

If you capture USB traffic yourself, **filter it before sharing**: a raw capture also records your
keyboard and other devices. See [the capture guide](docs/WINDOWS-USBCAP-CAPTURE.md).

## Tests (no hardware needed, run on Linux)

```sh
make test
```

## Legal

Source files are marked GPL-2.0-or-later in their headers; the repository's [LICENSE](LICENSE) file
is MIT. This project is not affiliated with KWorld or ASICEN. The firmware and the vendor driver archive under `firmware/` and `driver/`
belong to their owners and are not covered by either licence. Use at your own risk.
