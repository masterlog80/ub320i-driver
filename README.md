# UB320-i Linux driver (ワンセグ / 1seg TV tuner)

Linux support for the **KWorld PlusTV KW-UB320-i** USB ISDB-T tuner (ASICEN ASV5211).
USB ID `1738:5211` before the firmware is loaded, `1b80:b320` after.

There are two drivers. Pick by whether your kernel has DVB support:

```sh
grep CONFIG_MEDIA_DIGITAL_TV_SUPPORT /boot/config-$(uname -r)   # =y or =m means DVB support
```

| | A. Kernel module | B. Userspace (Python) |
| --- | --- | --- |
| For | Kernels with DVB | Any kernel, Docker, K3s |
| You get | `/dev/dvb/adapter0` (works with `dvbv5-scan`, `ffmpeg`, ...) | MPEG-TS over HTTP |
| Tested on hardware | Ubuntu 24.04, kernel 6.8, VM with USB passthrough | Single-channel tool: Ubuntu 24.04 VM and an ARMbian 5.4 board |

Not yet tested on hardware: the tuner service in B (`ub320i_daemon.py`), and full-stream capture
(`dvbv5-zap -P`) in A.

Use one driver at a time: only one can hold the tuner.

## Requirements

- Linux with root access (`sudo`), and the tuner on a USB port of the machine (a VM needs the USB
  device passed through; see Troubleshooting).
- A: `gcc`, `make` and the headers of the running kernel (see the install command).
- B: Python 3.8 or newer and `python3-usb` (libusb), or Docker.
- Japanese ISDB-T broadcasts (UHF channels, 6 MHz) and an antenna that receives them.

## A. Kernel module

### Install

```sh
sudo apt install build-essential git linux-headers-$(uname -r) \
    linux-modules-extra-$(uname -r) keyutils dvb-tools
git clone https://github.com/masterlog80/ub320i-driver.git
cd ub320i-driver
sudo make install-service      # builds and installs the module, firmware, service and tools
```

Unplug and replug the tuner, then check:

```sh
systemctl status ub320i-dvb    # "DVB adapter registered" in the log
ls /dev/dvb/adapter0           # demux0  dvr0  frontend0
```

When the tuner appears, the `ub320i-dvb` service loads the module, which uploads the firmware,
and registers the DVB adapter. The driver also needs a random 16-byte seed (the chip never checks
it); one is generated on first use in `/etc/ub320i/ap-key.bin`, so you do not have to provide one.

### Use

Record 30 seconds of channel 24 (any player opens the result):

```sh
sudo ub320i_capture 24 30 ch24.ts
```

Find the channels that work at your location with the standard tools. The chip sends no PAT, so the
driver adds one, which is what lets `dvbv5-scan` find the service:

```sh
for ch in $(seq 13 62); do printf '[Channel %d]\n\tDELIVERY_SYSTEM = ISDBT\n\tFREQUENCY = %d\n\tBANDWIDTH_HZ = 6000000\n\tINVERSION = AUTO\n\n' \
    $ch $((473142857 + 6000000*(ch-13))); done > jp-uhf.conf
sudo dvbv5-scan -a 0 -o channels.conf jp-uhf.conf     # a few minutes; lists the services found
```

### Uninstall

```sh
sudo make uninstall-service    # removes the module, firmware, service, rules and tools
```

Your settings (`/etc/default/ub320i`) and the generated key (`/etc/ub320i/`) are kept; delete them
by hand if you want them gone.

### Notes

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
git clone https://github.com/masterlog80/ub320i-driver.git
cd ub320i-driver
docker build -f userspace/Dockerfile -t ub320i-stream .
docker run -d --name ub320i --restart unless-stopped --privileged \
    -v /dev/bus/usb:/dev/bus/usb -p 8080:8080 ub320i-stream
docker logs ub320i             # "ready: http://0.0.0.0:8080/"
```

To keep the image in your own registry (so your K3s nodes or other machines can pull it), build a
multi-architecture image and push it:

```sh
docker run --privileged --rm tonistiigi/binfmt --install all        # once: lets this machine build for other CPUs
REGISTRY=registry.example.lan:5000 scripts/docker-image.sh push      # add INSECURE_REGISTRY=1 for plain HTTP
```

Defaults: image `ub320i-stream`, platforms `linux/arm64,linux/amd64`, tag from `git describe`
(see the comments in [scripts/docker-image.sh](scripts/docker-image.sh) to change them). The image
contains the firmware (see Legal), so use a registry you control.

### Or run as a systemd service (no Docker)

```sh
sudo apt install python3-usb git
git clone https://github.com/masterlog80/ub320i-driver.git
cd ub320i-driver
sudo make install-userspace
sudo systemctl enable --now ub320i-tuner
journalctl -u ub320i-tuner -f           # "ready: http://0.0.0.0:8080/"
```

It starts at boot and restarts itself, including when the tuner is unplugged and plugged back in
(while no tuner is attached it logs a "not found" line every 10 seconds). Settings, such as the
address it listens on, are in `/etc/default/ub320i-tuner`. It cannot run together with the kernel
module's service (A): starting one stops the other.

### Check

```sh
curl http://localhost:8080/healthz      # "idle" when the tuner is ready
```

### Use

Replace `HOST` with the machine's address (`localhost` on the same machine):

```sh
curl 'http://HOST:8080/probe?channel=24'                           # lock and signal quality
ffplay 'http://HOST:8080/stream.ts?channel=24'                     # watch (VLC works too)
curl -m 60 -o rec.ts 'http://HOST:8080/stream.ts?channel=24'       # record 60 s
curl http://HOST:8080/status.json
```

Changing channel is just asking for another `channel=`. The tuner receives one channel at a time.
The service has no authentication: keep it on a trusted network.

API details and a K3s example: [userspace/README.md](userspace/README.md).
To check a recording without ffmpeg: `python3 userspace/ub320i_tscheck.py rec.ts`.

### Without sudo

```sh
sudo make install-rules        # grants the "video" group access to the tuner; replug it
sudo usermod -aG video $USER   # then log out and in
```

### Uninstall

```sh
docker rm -f ub320i && docker rmi ub320i-stream     # Docker: nothing else is installed
sudo make uninstall-userspace                       # systemd service (keeps /etc/default/ub320i-tuner)
```

## Troubleshooting

| Symptom | What to do |
| --- | --- |
| `lsusb` shows neither `1738:5211` nor `1b80:b320` | Try another USB port, without a hub. In a VM, pass the USB *port* through, not the device ID: the ID changes from `1738:5211` to `1b80:b320` when the firmware loads (Proxmox: `host=1-6`, using your own port path). |
| B: "the kernel driver (ub320i_fw) is bound" | `sudo systemctl stop ub320i-dvb; sudo rmmod ub320i_fw`, or pass `--detach`. |
| `"locked": false` | Check the antenna and try other channels (13-62); which ones work depends on where you are. |
| Startup failed / service in state `error` | Unplug and replug the tuner and retry. Docker and the systemd service restart themselves. |
| A: `Unknown symbol` or `dvb_core` missing | Install `linux-modules-extra-$(uname -r)`, then `sudo modprobe dvb_core`. |
| A: `Key was rejected by service` | Secure Boot is on; turn it off or sign the module. |
| Permission denied | Use `sudo`, or see "Without sudo". |

## Channels

Japanese UHF channels 13 to 62 (the tools accept 13 to 68). Which ones work depends on where you
are: probe them and keep those that report `"locked": true`. Frequency in Hz =
`473142857 + 6000000 × (channel − 13)`.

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

Needs `gcc`, `make` and Python 3; `ffmpeg` is optional (more checks run when it is installed).

```sh
make test
```

## Legal

Source files are marked GPL-2.0-or-later in their headers; the repository's [LICENSE](LICENSE) file
is MIT. This project is not affiliated with KWorld or ASICEN. The firmware and the vendor driver archive under `firmware/` and `driver/`
belong to their owners and are not covered by either licence. Use at your own risk.
