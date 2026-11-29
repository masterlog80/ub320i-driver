# UB320-i kernel bring-up: firmware loader

This directory contains the first native Linux kernel component for the KWorld
UB320-i (AsicEN ASV5211). It is intentionally limited to the verified
cold-boot firmware upload. It is **not yet a complete DVB driver** and does
not register a DVB adapter or frontend.

## Scope

The module matches only cold bootloader USB ID `1738:5211`. It requests
`ub320i.fw` through the Linux firmware loader and sends the four confirmed
vendor control-OUT transfers:

| Request | Firmware offset (`wValue`) | Length | `wIndex` |
|---|---:|---:|---:|
| `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

The image must be exactly 16 KiB. Only 10 KiB are sent; the non-contiguous
offsets are intentional and match the vendor loader and the successful
2026-11-29 capture. Each transfer is checked for a complete byte count.

The module does not send any operational `0x02`–`0x17` requests. It does
not reset, tune, start a pipe, read bulk endpoints, or register DVB devices.
After a successful upload the device is expected to disconnect and
re-enumerate as warm ID `1b80:b320`; warm-device support is a later stage.

## Build

On Ubuntu 24.04, install the matching headers and build tools:

```bash
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r)
make
```

The current source has also passed a preliminary `W=1` module build against
Linux 6.12.107 headers. It has **not** yet been built against the target
Ubuntu 24.04.5 kernel (6.8.0-151-generic) or tested with the physical tuner.

## Install

From this directory:

```bash
sudo make install
```

This installs the module under the running kernel's `extra` directory and
the firmware at `/lib/firmware/ub320i.fw`, then runs `depmod -a`.

## Deliberate firmware-load test

**Binding this module starts the firmware upload immediately.** The upload can
start either when the module is loaded while the cold device is already
connected, or automatically when the cold device is plugged in after the
module has loaded. Do not install/load it or connect the tuner unless you are
ready to perform this test.

1. Connect the tuner in its cold `1738:5211` state.
2. In one terminal, start the kernel log monitor:

   ```bash
   sudo dmesg -w
   ```

3. In a second terminal, load the module:

   ```bash
   sudo modprobe ub320i_fw
   ```

   If the module was already loaded before the tuner was connected, USB
   modalias autoload should bind it when the device appears.

4. Confirm that the device disconnects and re-enumerates as the warm ID:

   ```bash
   lsusb -d 1b80:b320
   ```

Do not run this test unless you are ready to upload firmware to the tuner.
If a transfer fails part-way through, unplug/replug or power-cycle the tuner
before retrying. This module does not attempt an undocumented recovery/reset
command.

## Next implementation stages

1. Add warm-ID handling and verified ASV5211 startup/control operations.
2. Resolve the exact demodulator/tuner I2C transaction serialization and
   implement the ISDB-T channel table programming.
3. Reconstruct and test the packet transform against the existing capture.
4. Add the DVB-USB v2 adapter/frontend and bulk stream integration only after
   the demodulator and packet path are validated.

The current Linux host inventory established that Ubuntu 24.04.5 has DVB core,
DVB-USB and DVB-USB v2 modules available. The eventual adapter can use the
kernel DVB-USB v2 framework rather than implementing DVB registration and
URB plumbing from scratch.
