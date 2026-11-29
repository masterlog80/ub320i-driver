# KWorld UB320-i (ASV5211) Linux USB research

> **Status: Linux kernel bring-up.** The repository now includes an out-of-tree kernel module for the verified cold-boot firmware upload. It is the first native Linux driver component, not yet a complete DVB receiver: warm-device initialization, tuner control, packet transformation and DVB frontend/stream registration remain in development. The earlier Python tuner and DVB-USB prototype used an incorrect operational register protocol and remain archived as disabled historical references.

The implementation strategy is now **kernel-driver-first**, using the recovered vendor protocol as evidence and the Linux DVB-USB v2 framework for eventual DVB integration. No unverified operational commands are included in the new firmware-loader module.

## Hardware identity

| Property | Value | Evidence |
|---|---|---|
| Product | KWorld UB320-i | Vendor driver package |
| Bridge | AsicEn ASV5211 | Vendor / hardware investigation |
| Reception | Japanese ISDB-T ONE SEG | Product identification |
| Cold / bootloader USB ID | `1738:5211` | Vendor INF/configuration |
| Warm / firmware-loaded USB ID | `1b80:b320` | Vendor INF/configuration |
| Japanese UHF channel plan | Channels 13–68, 6 MHz raster | Channel-plan information |

USB identifiers and descriptors are useful for identifying the device. They do not establish that startup, tuning, lock detection or transport-stream delivery works.

## Current development status

| Area | What is known | What remains |
|---|---|---|
| USB identity | Cold and warm IDs above | Reconfirm descriptors on the current Linux and Windows hosts |
| Firmware upload | Vendor-embedded 16 KiB image recovered and SHA-256 verified against `firmware/ub320i.fw`; Windows capture confirms the four OUT segments and warm re-enumeration | Test the verified image through the Linux loader, then verify warm enumeration and operation |
| Operational commands | Several request IDs and broad roles observed on hardware | Full setup-packet fields, payloads, return values and ordering |
| Startup | Hardware reset pulse, delays, retries and chip-ID validation are required | Exact GPIO operation, polarity, timings, retry policy and chip-ID bytes |
| Tuning | 56-entry channels 13–68 table recovered; routine selects within ±1 MHz and supplies values for selectors 5/6/7 | Reconcile the I²C-gate command sequence, USB request direction and capture fields |
| Streaming | Capture confirms 188-byte `0xC7` sync framing, 16-byte discontinuity and failed capability probe selecting the AES path | Recover the dynamic AES context inputs, decrypt packets and validate PAT/PMT/PES/adaptation fields |
| Linux DVB | A new DVB-capable Linux host is available | Confirm DVB-USB v2 support, headers and exported symbols on that host |

A first Windows USBPcap session was collected on 2026-11-29. It confirms the four firmware OUT transfers, warm-device enumeration, vendor control traffic and sustained reads from endpoint `0x81`. The user confirmed that the official KWorld application displayed actual live, moving TV video during this capture. This is now the successful end-to-end reference session. The capture confirms the driver's alternate `0xC7` marker at 188-byte spacing, except for one 16-byte discontinuity. The `bRequest=0x02` capability probe returned `00 11` on all 20 index-0 attempts; because the driver expects a leading `01`, its alternate AES transform path is selected. The AES context is dynamically derived from two 16-byte blocks supplied through Kernel Streaming property ID 9 (a 32-byte property payload), plus device-state bytes. USBPcap does not contain that upper-layer property payload, so packet decryption and full TS validation remain outstanding. Details and unresolved fields are in [the capture analysis](docs/USBPCAP-ANALYSIS-2026-11-29.md). See [the Windows capture guide](docs/WINDOWS-USBCAP-CAPTURE.md) for repeat captures.

The original KWorld Windows driver archive is present under `driver/Windows/`. Its package layout, x86/x64 driver identities, BDA filter declarations, binary hashes, firmware extraction and transfer path are documented in [the static driver analysis](docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md). The binaries were inspected statically only; none were executed.

## Operational protocol findings

The x64 vendor BDA driver now provides additional static details for several request families. These remain **reverse-engineering findings**, not permission to issue experimental commands; see [the full disassembly notes](docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

| Request | Observed role |
|---|---|
| `0x17` | Register-read helper; one-byte selector in `wValue`, status-prefixed response |
| `0x03`, `0x02` | I²C-related request family; exact write semantics remain unresolved |
| `0x08` | I/O pin operation and one-byte readback |
| `0x04`, `0x05` | Bridge-register family |
| `0x06`, `0x07` | Pipe start/stop, one-byte response |
| `0x13` | Initialization parameter operation; captured 16-entry sequence and four repeated `391E` calls exactly match the vendor's dynamic runtime array |
| `0x14` | Generic vendor IN operation; mode-4 builder copies caller byte `0x01` into `wIndex`, matching the captured `wIndex=1` |

Other commands exist and have not been fully catalogued. The captured `0x13` runtime initialization array matches the vendor's dynamic sequence. The `0x14` setup fields are now explained: its mode-4 builder initially clears `wIndex` but then copies one caller byte (`0x01`) into the low index byte, producing captured `wIndex=1`. Hardware-side semantics and ordering still need to be established before implementation.

### Important distinction in the Windows disassembly notes

The Windows BDA driver uses URB function `0x17` (`URB_FUNCTION_VENDOR_DEVICE`) for vendor control transfers; this is not the USB setup packet's `bRequest`. The x64 `bRequest=0x14` builder first clears `wIndex`, then copies caller data starting at the low index byte. In the captured mode-4 path, caller routine `0x1A8E8` supplies a one-byte buffer containing `0x01`, giving `wValue=0x02EE`, `wIndex=0x0001`, and `wLength=2`; the x86 builder has the same layout. The installed SYS hash (`c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8`) exactly matches the package x64 SYS. The same driver uses `bRequest=0x17` for a register-read helper.

See [protocol status](docs/PROTOCOL-STATUS.md) for the evidence boundary and unresolved details.

## Tuner programming

Tuning is not a 32-bit frequency write to a guessed bridge register.

The observed tuner programming path invokes three register-indexed operations through the demodulator's I²C gate. Their values are selected from a 56-entry table in the reference driver; the exact on-wire write serialization remains under investigation.

The recovered 56-record table is documented in [TUNER-CHANNEL-TABLE-2026-11-29.md](docs/TUNER-CHANNEL-TABLE-2026-11-29.md). It maps channels 13–68 to 473000–803000 kHz and provides two channel-specific bytes. The frequency routine selects a record within ±1000 kHz and invokes helper operations with selectors 5, 6 and 7; selector 5 uses constant `0x70`.

The precise demodulator-gate protocol and on-wire tuner data serialization are still unresolved. In particular, the shared x64 control helper marks these vendor requests as IN, so do not treat prefilled receive buffers as proven OUT payloads.

## Startup and device identification

The x64 driver now exposes a GPIO initialization sequence using `bRequest=0x08`: `wValue=0x0C00` (80 ms), `0xF4F4` (100 ms), followed by device-index-dependent values (`0xFFFF/0xFF00/0xFFFF` or `0x80FF/0x8000/0x80FF`) with 50 ms waits. It later issues `0x0400`/`0xF000` and, for index zero, `0x0808` with a 200 ms wait. Register-2 response `16 52` selects type `0x16`; an alternate response such as the capture's `11 52` selects type `0x11`. The exact GPIO pin mapping, polarity and physical reset edge remain unknown.

The old prototype's writes labelled “hardware reset” were sent through an unverified register interface. They are not a substitute for the actual hardware startup sequence.

## USB endpoints and streaming

The warm device has two bulk IN endpoints, `0x81` and `0x82`. In the 2026-11-29 session, the application used only `0x81`; no transfer on `0x82` was observed. A `bRequest=0x06` call preceded endpoint `0x81` reads and `bRequest=0x07` calls appeared during teardown, consistent with the reported pipe start/stop roles.

The 3,545,088-byte endpoint `0x81` payload contains `0xC7` at successive 188-byte boundaries except for one 16-byte discontinuity. The 16-byte block begins at raw offset 2,369,928 inside a 4096-byte completion at local offset 392. Diagnostic removal of those 16 bytes yields 18,856 candidate packets plus 144 trailing bytes. The capture's 20 capability probes (`0x02`, `wValue=0x095A`, `wIndex=0`) all return `00 11`; the driver expects status byte `01`, so the type-0x11 AES path is active. Header checks show no TEI but also 85 adaptation-field violations, no PID0/PAT, and no PES start codes. The dynamic AES context comes from a 32-byte Kernel Streaming property-ID-9 payload (two 16-byte inputs) plus device-state fields; this upper-layer property is not present in USBPcap. This is not yet a validated TS stream. See [the capture analysis](docs/USBPCAP-ANALYSIS-2026-11-29.md) and [the static driver analysis](docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

## Firmware upload

The cold device enumerates as `1738:5211`; after firmware upload it is expected to re-enumerate as `1b80:b320`.

Static analysis of the KWorld loader identified this transfer layout:

| Segment | Request | Offset (`wValue`) | Length | `wIndex` |
|---:|---:|---:|---:|---:|
| 1 | `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| 2 | `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| 3 | `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| 4 | `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

The original `AS11Loader.sys` embeds a 16 KiB encrypted firmware payload. Static analysis recovered it by subtracting one from each stored byte and applying AES-128-ECB decryption with the key embedded in the loader. The recovered image is 16,384 bytes and its SHA-256 (`46d0b61554f436516445a8aafbc7114de434cc7d13a8bc964cb870d68c090967`) matches the existing `firmware/ub320i.fw` hash exactly. The x86 and x64 vendor loaders contain identical encoded payloads and both recover the same hash. This verifies the checked-in image against the vendor loader package; it does not by itself prove successful Linux initialization or reception.

To reproduce the extraction offline (no USB access), install `unzip` and the Python `cryptography` package, then extract either architecture's loader and run the verifier:

~~~bash
sudo apt install unzip python3-cryptography
unzip -p driver/Windows/Driver_UB320i_V1.09.10.26.091026.zip \\
  Data/x64/AS11Loader.sys > /tmp/AS11Loader.sys
python3 scripts/extract_firmware.py /tmp/AS11Loader.sys \\
  --output /tmp/ub320i-recovered.fw
sha256sum /tmp/ub320i-recovered.fw
~~~

The extractor validates the PE architecture, payload location/signature, adjacent `wIndex` marker and final SHA-256 before writing the output. It supports both x86 and x64 loader binaries. The four firmware requests upload 10,240 bytes from offsets `0x0000`, `0x2000`, `0x2800` and `0x3800`; the complete 16 KiB image is not sent as one contiguous transfer.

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

## Native Linux kernel driver

The first out-of-tree kernel component is in [`kernel/`](kernel/README.md). It matches only the cold bootloader ID `1738:5211`, requests the verified `ub320i.fw` through the kernel firmware loader, and performs the four captured control-OUT transfers. It intentionally does not send any tuner/GPIO/I2C/bridge/pipe commands, bind the warm ID, or register a DVB frontend yet.

Build and installation instructions are in [kernel/README.md](kernel/README.md). The first deliberate hardware test should verify cold-to-warm re-enumeration as `1b80:b320`. Only after that succeeds should warm-device startup and DVB integration be added.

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
│   ├── TUNER-CHANNEL-TABLE-2026-11-29.md
│   ├── USBPCAP-ANALYSIS-2026-11-29.md
│   ├── WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md
│   └── WINDOWS-USBCAP-CAPTURE.md
├── firmware/
│   └── ub320i.fw
├── load_firmware.py
├── scripts/
│   ├── extract_firmware.py
│   └── inspect_ub320i_capture.py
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

## Presto! PVR key derivation research

The installed Presto! PVR 8.21.00 binaries identify the property-ID-9 application path. The driver mixes AES-128 final round keys derived from the selected AP key, the HPVR-generated PC key, and the device identity block from the existing capture. The device block and mode-0 packet-AES path are resolved; only the local `NsDEV.ini` `[Test] DisableEncryption` selection remains unknown. The DLL passes the relative filename `NsDEV.ini` to `GetPrivateProfileIntA`, so Windows resolves it against HPVR's process current working directory (typically its shortcut Start-in directory). See [the application analysis](docs/PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md) and [the property-ID-9 analysis](docs/KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md).

## Current acceptance criteria

The next steps should be evidence-driven and independently verifiable:

1. Determine the effective `NsDEV.ini` `[Test] DisableEncryption` setting for the HPVR process working directory, derive the HPVR PC key locally without disclosing machine identifiers, and verify the AP/PC/device three-round-key AES seed.
2. Apply the verified packet transform and validate adaptation fields, continuity counters, PAT/PMT and PES data on the resulting stream.
3. Determine the device-side meaning of the mode-4 `bRequest=0x14` operation and correlate it with the neighboring bridge/tuner-control transactions; its captured `wIndex=1` setup field is now explained by the caller-buffer copy.
4. Confirm the I²C-gate and tuner selector 5/6/7 operations on the wire.
5. Complete the GPIO pin/polarity/reset and retry interpretation.
6. Establish pipe/PID mapping and then implement/test the Linux userspace path before DVB kernel integration.

A successful firmware upload, descriptor enumeration, frontend registration or mocked test is not proof of reception. The project is not a working DVB tuner until a valid transport stream has been captured and checked.

## Licensing and vendor materials

- Repository support code follows the repository license.
- The firmware image is third-party material; the repository license does not grant redistribution rights.
- The original vendor Windows driver ZIP is retained as research material. Its binaries are proprietary and must not be executed as part of Linux bring-up; see the static analysis notes under `docs/`.
