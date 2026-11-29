# KWorld UB320-i (ASV5211) Linux USB research

> **Status: research / bring-up stage. This repository does not yet contain a verified tuner or MPEG-TS capture implementation.** The earlier Python tuner and DVB-USB module used an incorrect operational register protocol. Those sources are retained as disabled historical references, not as usable drivers.

The current development strategy is **userspace-first protocol reconstruction**, while keeping Linux DVB integration as a future option. A new Linux machine with DVB support is now available; its exact DVB-USB v2 configuration still needs to be checked before deciding whether the kernel prototype can be revived.

## Hardware identity

| Property | Value | Evidence |
|---|---|---|
| Product | KWorld UB320-i | Vendor driver package |
| Bridge | AsicEn ASV5211 | Vendor / hardware investigation |
| Reception | Japanese ISDB-T ONE SEG | Product identification |
| Cold / bootloader USB ID | `1738:5211` | Vendor INF/configuration |
| Warm / firmware-loaded USB ID | `1b80:b320` | Vendor INF/configuration |
| Japanese UHF channel plan | Channels 13–52, 6 MHz raster | Channel-plan information |

USB identifiers and descriptors are useful for identifying the device. They do not establish that startup, tuning, lock detection or transport-stream delivery works.

## Current development status

| Area | What is known | What remains |
|---|---|---|
| USB identity | Cold and warm IDs above | Reconfirm descriptors on the current Linux and Windows hosts |
| Firmware upload | Four segment layout identified in the vendor loader | Verify the checked-in image against the vendor image and capture a live upload |
| Operational commands | Several request IDs and broad roles observed on hardware | Full setup-packet fields, payloads, return values and ordering |
| Startup | Hardware reset pulse, delays, retries and chip-ID validation are required | Exact GPIO operation, polarity, timings, retry policy and chip-ID bytes |
| Tuning | Three tuner I²C writes through the demodulator gate | Complete I²C sequence and 56-entry table |
| Streaming | Two bulk IN endpoints; bridge pipe commands observed | Pipe/PID parameters, endpoint mapping, correct ordering and valid TS capture |
| Linux DVB | A new DVB-capable Linux host is available | Confirm DVB-USB v2 support, headers and exported symbols on that host |

A first Windows USBPcap session was collected on 2026-11-29. It confirms the four firmware OUT transfers, warm-device enumeration, vendor control traffic and sustained reads from endpoint `0x81`. The user confirmed that the official KWorld application displayed actual live, moving TV video during this capture. This is now the successful end-to-end reference session. The raw bulk payload does not show conventional MPEG-TS sync at the tested strides, so the next task is to reconstruct the Windows driver's framing/processing path rather than assume reception failed. Details and unresolved fields are in [the capture analysis](docs/USBPCAP-ANALYSIS-2026-11-29.md). See [the Windows capture guide](docs/WINDOWS-USBCAP-CAPTURE.md) for repeat captures.

The original Windows-driver reference path is retained under `driver/Windows/`. Note that the checked-in ZIP is only a 2-byte CRLF placeholder, not a usable driver archive; see [the Windows reference note](driver/Windows/README.md).

## Operational protocol findings

The following request families were reported from direct UB320-i hardware investigation. These are **request identifiers and high-level roles only**, not complete USB command definitions.

| Request | Observed role |
|---|---|
| `0x17` | Register read |
| `0x03`, `0x02` | I²C operations |
| `0x08` | I/O pin operations |
| `0x04`, `0x05` | Bridge-register operations |
| `0x06`, `0x07` | Start and stop a pipe |

Other commands exist and have not been fully catalogued. Direction, `bmRequestType`, `wValue`, `wIndex`, transfer lengths, payload encodings, response semantics and ordering must be established from hardware evidence before implementation.

### Important distinction in the Windows disassembly notes

The previous README described an observed Windows path with:

- URB function `0x17` (`URB_FUNCTION_VENDOR_DEVICE`);
- USB setup packet `bRequest = 0x14`;
- `wValue = (opcode << 8) | 0x00EE`;
- `wIndex = 0x0000`;
- a two-byte response.

The URB function is a Windows request type; it is **not** the USB setup packet's `bRequest` field. Separately, hardware investigation has identified request `0x17` as a register-read command. These observations must not be conflated. The Windows capture should show the actual setup packet fields and help correlate both paths.

See [protocol status](docs/PROTOCOL-STATUS.md) for the evidence boundary and unresolved details.

## Tuner programming

Tuning is not a 32-bit frequency write to a guessed bridge register.

The observed tuner programming path uses three writes to the tuner over I²C through the demodulator's I²C gate. The write values are selected from a 56-entry table in the reference driver.

The repository does not yet contain the verified table bytes or the complete transaction definition. The tuner I²C address, gate-open/gate-close sequence, write payloads, repeated-start/stop behavior and per-operation response handling must be extracted before tuning is implemented.

Do not translate the Japanese channel raster directly into guessed register values.

## Startup and device identification

The device requires a hardware reset pulse, required delays, retry handling and a chip-ID read. The exact reset pin/request, polarity, pulse width, wait times, retry conditions and expected chip-ID bytes still need to be recorded from the reference driver or USB capture.

The old prototype's writes labelled “hardware reset” were sent through an unverified register interface. They are not a substitute for the actual hardware startup sequence.

## USB endpoints and streaming

The warm device has two bulk IN endpoints, `0x81` and `0x82`. In the 2026-11-29 session, the application used only `0x81`; no transfer on `0x82` was observed. A `bRequest=0x06` call preceded endpoint `0x81` reads and `bRequest=0x07` calls appeared during teardown, consistent with the reported pipe start/stop roles.

The captured session contains about 3.5 MB of endpoint `0x81` data. A byte-level check did not find the regular 188-byte MPEG-TS sync pattern, so the data is not yet a validated TS capture. Pipe/PID parameters, endpoint mapping, and actual stream framing remain unresolved. See [the capture analysis](docs/USBPCAP-ANALYSIS-2026-11-29.md).

## Firmware upload

The cold device enumerates as `1738:5211`; after firmware upload it is expected to re-enumerate as `1b80:b320`.

Static analysis of the KWorld loader identified this transfer layout:

| Segment | Request | Offset (`wValue`) | Length | `wIndex` |
|---:|---:|---:|---:|---:|
| 1 | `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| 2 | `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| 3 | `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| 4 | `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

The image in `firmware/ub320i.fw` is 16,384 bytes, but it has not yet been compared byte-for-byte with an image extracted from the original vendor package. A matching size and successful re-enumeration do not prove image provenance or successful tuner initialization.

Preview the transfer plan without sending USB commands:

~~~bash
python3 load_firmware.py firmware/ub320i.fw --dry-run
~~~

A real firmware upload changes the device and should be run only when deliberately performing a firmware-load test:

~~~bash
sudo python3 load_firmware.py firmware/ub320i.fw
~~~

## Safe USB descriptor probe

`ub320i_probe.py` enumerates the cold and warm devices and prints their configurations, interfaces, alternate settings and endpoint descriptors.

It is deliberately passive: it does not claim or detach interfaces, send vendor control requests, read bulk endpoints, or write to the device.

Install PyUSB and run:

~~~bash
python3 -m pip install pyusb
python3 ub320i_probe.py
python3 ub320i_probe.py --json
~~~

Optional USB permissions can be installed with:

~~~bash
sudo make install-rules
~~~

The rules grant USB-device access only. They do not create DVB nodes or enable DVB support in the kernel.

## Linux DVB integration

A previous target used Armbian kernel `5.4.125-legacy-sunxi64`, which lacked the required TV/DVB support. A new Linux system with DVB support is now available, so kernel integration should be reassessed against that system rather than ruled out in general.

Before attempting a kernel build, collect:

~~~bash
uname -a
grep -E 'CONFIG_(MEDIA_SUPPORT|MEDIA_USB_SUPPORT|DVB_CORE|DVB_USB|DVB_USB_V2)=' \
    /boot/config-$(uname -r) 2>/dev/null || true
zcat /proc/config.gz 2>/dev/null | \
    grep -E 'CONFIG_(MEDIA_SUPPORT|MEDIA_USB_SUPPORT|DVB_CORE|DVB_USB|DVB_USB_V2)=' || true
lsmod | grep -E '^(dvb|media)' || true
find /lib/modules/$(uname -r) -type f \
    \( -name '*dvb-usb*' -o -name 'dvb_core*' \) -print 2>/dev/null
~~~

The presence of `CONFIG_DVB_CORE` alone is not sufficient: the exact DVB-USB v2 framework, matching kernel source/header availability and exported symbols must also be checked.

The old kernel prototype is retained under `research/legacy/` as a disabled reference. It must not be built or loaded: it still contains the incorrect `0x90`/`0x91` protocol and provisional tuning/status/stream logic. Once userspace operations are verified, we can decide whether to port the corrected protocol into a DVB frontend for the new kernel.

## Historical prototypes

The following previous files have been moved out of active paths and stored as text-only historical references:

| Archived reference | Why it is disabled |
|---|---|
| `research/legacy/asv5211.c.txt` | Kernel code sends the unverified `0x90`/`0x91` requests and uses guessed tuning/status/stream registers |
| `research/legacy/ub320i_driver.py.txt` | Python tuner sends the same unverified requests and writes frequency to a guessed register |
| `research/legacy/ub320i_explore.py.txt` | Contains arbitrary vendor writes and a request scan that sends `0xAA` to unknown requests |
| `research/legacy/build_dvb.sh.txt` | Build/install helper for the disabled kernel prototype |
| `research/legacy/driver-Makefile.txt` | Kbuild file for the disabled kernel prototype |

These files are kept for historical comparison only. Do not rename them back to executable source files or run them against the physical tuner. Their original executable versions also remain in Git history.

## Repository layout

~~~text
ub320i-driver/
├── README.md
├── LICENSE
├── Makefile
├── docs/
│   ├── PROTOCOL-STATUS.md
│   ├── USBPCAP-ANALYSIS-2026-11-29.md
│   └── WINDOWS-USBCAP-CAPTURE.md
├── firmware/
│   └── ub320i.fw
├── load_firmware.py
├── ub320i_probe.py
├── driver/
│   ├── 90-ub320i.rules
│   └── Windows/
│       ├── README.md
│       └── Driver_UB320i_V1.09.10.26.091026.zip
├── rules/
│   └── 99-ub320i.rules
└── research/
    └── legacy/
        ├── asv5211.c.txt
        ├── build_dvb.sh.txt
        ├── driver-Makefile.txt
        ├── ub320i_driver.py.txt
        └── ub320i_explore.py.txt
~~~

## Current acceptance criteria

The next steps should be evidence-driven and independently verifiable:

1. Determine the framing/decoding and Windows-side processing of the captured endpoint `0x81` payload, using the confirmed live-preview session as the success reference.
2. Reconcile the captured request fields and the `bRequest=0x14` `wIndex` discrepancy with the command families in `docs/PROTOCOL-STATUS.md`.
3. Verify the firmware image provenance.
4. Reconstruct and test startup, including reset and chip-ID.
5. Reconstruct the complete tuner I²C transaction and 56-entry table.
6. Establish pipe/PID configuration and endpoint mapping.
7. Capture a nonempty stream and validate MPEG-TS sync and tables.
8. Reassess kernel DVB integration on the new Linux machine.

A successful firmware upload, descriptor enumeration, frontend registration or mocked test is not proof of reception. The project is not a working DVB tuner until a valid transport stream has been captured and checked.

## Licensing and vendor materials

- Repository support code follows the repository license.
- The firmware image is third-party material; the repository license does not grant redistribution rights.
- Vendor Windows binaries are proprietary and are not included as a usable package. The original ZIP path is retained as a 2-byte placeholder for reference only; see `driver/Windows/README.md`.


## New Linux host: Ubuntu 24 inventory

A read-only inventory script is available for the new Ubuntu 24 VM:

~~~bash
bash scripts/ubuntu-dvb-check.sh | tee ubuntu-dvb-inventory.txt
~~~

It checks the running kernel's DVB configuration, DVB-related modules, headers, USB enumeration and DVB device nodes. It does not load modules or send USB requests. See [Linux host inventory](docs/LINUX-HOST-INVENTORY.md) for interpretation and next steps.



The first Ubuntu 24.04.5 inventory confirmed DVB core, DVB-USB v1/v2 modules, matching 6.8.0-151 kernel headers and USB passthrough of the cold `1738:5211` device. See [the recorded inventory](docs/UBUNTU-24-INVENTORY-2026-11-29.md). The dated inventory is the host baseline for the kernel-driver-first work; the initial native firmware-loader stage is tracked in draft PR #8. The Linux firmware-upload test has not yet been performed.
