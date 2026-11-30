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
The source also contains dormant, mockable GPIO/I2C transport functions and
one implementation of the secondary startup helper at VA `0x1A6C4`. These are
not called from `.probe`. It does not execute GPIO writes, `0x13` initialization
operations, tuner/I2C writes, bridge/pipe commands, tune channels, read bulk
endpoints, decrypt packets, or register DVB devices. It recognizes the observed device-type
responses `11 52` and `16 52`; any other two-byte response is rejected.

## Protocol request builders and host tests

The shared pure builder in `ub320i_protocol.h` describes vendor-IN setup
fields without performing USB I/O. The active chip-ID probe uses its
`0x17` register-read builder. The dormant transport helpers call the shared
builders for the captured `0x08` GPIO masked-update shape and reconstructed
`0x03` / `0x14` I2C-write-shaped requests. None of the operational helpers is
called by USB `.probe`.

Run the host-side serialization tests from the repository root:

```bash
make -C tests clean test
```

The tests compare all eight USB setup bytes, including little-endian
`wValue`, `wIndex` and `wLength`. They also exercise raw GPIO readback,
status-prefixed I2C responses, the retry limit, and the open/write/close
sequence (including gate closure after a target-write failure). They do not
open USB devices or send commands.

## Dormant operational transport helpers

The module now also contains an injected-I/O transport layer for the captured
GPIO and I2C request families. Its USB adapter uses a kmalloc-backed bounce
buffer for every control-IN response; the mock layer can run without USB.

- GPIO `0x08` performs one masked update and returns the one-byte value as raw
  readback. It does not interpret that byte as status `0x01`.
- I2C writes `0x03` and write-without-STOP `0x14` require a complete,
  status-prefixed response beginning with `0x01`. Each individual request
  retries up to 10 times with 10 ms gaps.
- The gated write helper performs `0x14` gate-open, one `0x03` target write,
  then `0x03` gate-close. Once gate-open succeeds it attempts gate-close even
  when the target write fails.

These functions are deliberately not called from USB `.probe`. The warm
probe remains read-only, and there is no automatic GPIO startup, tuner
initialization, tuning, bulk streaming or DVB registration. This change
provides mockable primitives only; the full startup ordering remains a separate
implementation stage. Run the host test target before using these helpers in a
hardware bring-up.

## Secondary startup helper (dormant)

`ub320i_transport_secondary_startup_helper()` represents one invocation of
the Windows helper at VA `0x1A6C4` for device index zero. It writes the 19
captured register/value pairs to encoded address byte `0xEE`, with the
recovered 10 ms waits after writes 1 and 18, then issues the eight captured
register/value pairs to encoded address byte `0xC0` using the gate-wrapped
transport. A failed operation aborts the current group; it does not replay the
whole sequence.

The helper is exposed through a dormant kernel adapter but is not called from
probe and is not enabled by a module parameter. The main Windows startup path
has multiple call sites around GPIO/capability phases; the exact mapping of
those call sites to the duplicated capture sequence is still being reconciled.
The captured `0x02 / wValue=0x095A` capability check is also not a successful
initialization command: it returned `00 11` on all ten attempts in each of two
observed clusters, while the Windows helper expects leading status `01`.
That result selects the type-`0x11` AES packet path. Do not treat it as a
fatal USB transport error or as proof of tuner readiness.

Run the expanded host suite with:

```bash
make -C tests clean test
```

It includes exact startup-helper ordering and early-abort tests. This remains
mock-only validation; no hardware test has been performed with the helper.

## Build

On Ubuntu 24.04, install the matching headers and build tools:

```bash
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r)
make
```

The request-builder and operational-transport revisions passed clean `W=1`
out-of-tree builds against the Ubuntu 24.04.5 target kernel
`6.8.0-151-generic`. Their `vermagic` matches the running kernel exactly.
The protocol and transport host tests pass with
`-std=c11 -Wall -Wextra -Werror -pedantic`. The newly added secondary-startup
helper test is pending validation on the target VM. GCC emitted only
a compiler executable-name warning (`gcc-13` versus
`x86_64-linux-gnu-gcc-13`; both report GCC 13.3.0). BTF generation was
skipped because `vmlinux` is unavailable; this did not fail the module
build. The installed firmware SHA-256 was
`46d0b61554f436516445a8afbc7114de434cc7d13a8bc964cb870d68c090967`.

Hardware validation was completed in two stages. The DMA-safe upload path
transferred all four captured firmware segments (10,240 bytes), after which
the device re-enumerated as `1b80:b320`. The final source revision, which also
includes the required USB `disconnect` callback, was then loaded against the
warm device; its read-only register-2 request returned status `01` and ID
`11 52`. A complete cold-to-warm cycle with this final callback revision has
not yet been repeated, so that lifecycle path remains a follow-up check.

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

For Proxmox USB passthrough, prefer the physical USB port rather than the
vendor/product ID: the tuner changes from `1738:5211` to `1b80:b320` after the
firmware upload. The tested VM mapping used `host=1-6`; use the port path that
matches your own host's USB topology.

## Next implementation stages

1. Reconcile the main Windows startup call sites with both capability-probe
   clusters and the two captured helper invocations; keep the helper dormant
   until that ordering is fully represented and reviewed.
2. Add the surrounding GPIO and capability-probe state machine behind an
   explicit, disabled-by-default bring-up gate. Do not run it from probe
   automatically.
3. Validate the startup path and then the channel programming / tuner lock
   sequence on hardware; encoded bytes `0xEE` and `0xC0` remain unnamed until
   their physical devices are identified.
4. Reconstruct and test the packet transform against the existing capture.
5. Add the DVB-USB v2 adapter/frontend and bulk stream integration only after
   the demodulator and packet path are validated.

The current Linux host inventory established that Ubuntu 24.04.5 has DVB core,
DVB-USB and DVB-USB v2 modules available. The eventual adapter can use the
kernel DVB-USB v2 framework rather than implementing DVB registration and
URB plumbing from scratch.
