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
  decoding the result, and every exit code.

**Not yet verified on hardware.** The kernel driver is the verified reference
(startup, tuning, streaming, decode, and a cold-boot service). Two things the
userspace tool changes and that need a hardware run: it sends random parameter
bytes directly instead of AES-derived ones (the chip only sees the bytes, and a
random AP key was verified to work), and it reads bulk data from a single pyusb
thread instead of 8 outstanding URBs.
