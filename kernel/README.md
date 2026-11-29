# UB320-i kernel bring-up: firmware loader

This directory contains the first native Linux kernel component for the KWorld
UB320-i (AsicEN ASV5211). It performs the verified cold-boot firmware upload
and a single read-only register-2 identification on the warm device. It is
**not yet a complete DVB driver** and does not register a DVB adapter or frontend.

## Scope

The module matches the cold bootloader USB ID `1738:5211` and the warm
firmware-loaded ID `1b80:b320`. On the cold device it requests `ub320i.fw`
through the Linux firmware loader and sends the four confirmed vendor
control-OUT transfers. On the warm device it performs one read-only register-2
identification request (`bRequest=0x17`, vendor IN, `wValue=0x0002`,
`wIndex=0`, `wLength=3`) and logs the status byte and two returned ID bytes.

| Request | Firmware offset (`wValue`) | Length | `wIndex` |
|---|---:|---:|---:|
| `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

The image must be exactly 16 KiB. Only 10 KiB are sent; the non-contiguous
offsets are intentional and match the vendor loader and the successful
2026-11-29 capture. Each transfer is checked for a complete byte count.

The warm probe sends only the captured read-only `0x17` register-2 request.
It does not issue GPIO writes, `0x13` initialization operations, tuner/I2C
writes, bridge/pipe commands, tune channels, read bulk endpoints, decrypt
packets, or register DVB devices. It recognizes the observed device-type
responses `11 52` and `16 52`; any other two-byte response is rejected.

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

5. Check the kernel log for the read-only register-2 response. For the
   captured UB320-i, the expected data bytes are `11 52` (preceded by status
   byte `01`). The driver also recognizes the documented alternate `16 52`
   device type. No GPIO or tuner initialization is performed.

Do not run this test unless you are ready to upload firmware to the tuner.
If a transfer fails part-way through, unplug/replug or power-cycle the tuner
before retrying. This module does not attempt an undocumented recovery/reset
command.

## Next implementation stages

1. Reconstruct and implement the verified warm-device GPIO/startup sequence,
   including the remaining request direction, return-value and retry details.
2. Resolve the exact demodulator/tuner I2C transaction serialization and
   implement the ISDB-T channel table programming.
3. Reconstruct and test the packet transform against the existing capture.
4. Add the DVB-USB v2 adapter/frontend and bulk stream integration only after
   the demodulator and packet path are validated.

The current Linux host inventory established that Ubuntu 24.04.5 has DVB core,
DVB-USB and DVB-USB v2 modules available. The eventual adapter can use the
kernel DVB-USB v2 framework rather than implementing DVB registration and
URB plumbing from scratch.
