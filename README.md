# KWorld UB320-i (ASV5211) Linux USB research

> **Status: native Linux USB bring-up verified; full DVB receiver still in development.** The current out-of-tree kernel module uploads the verified firmware and performs a captured read-only chip-ID probe on the warm device. GPIO startup, tuner/I²C control, stream decryption and DVB frontend/stream registration are not yet implemented. The earlier Python tuner and DVB-USB prototype used an incorrect operational register protocol and remain archived as disabled historical references.

The implementation strategy is **kernel-driver-first**, using the recovered vendor protocol as evidence and the Linux DVB-USB v2 framework for eventual adapter/frontend integration. The current kernel module handles the cold bootloader firmware upload and, after warm re-enumeration, one captured read-only chip-identification request. It does not issue unverified operational commands.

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
| USB identity | Cold ID `1738:5211` and warm ID `1b80:b320` both observed on Ubuntu; Proxmox physical-port passthrough (`host=1-6`) follows the product-ID change | Repeat enumeration after a clean power-cycle |
| Firmware upload | Verified 16 KiB image; DMA-safe upload path completed all four captured OUT transfers (10,240 bytes) and the tuner re-enumerated as `1b80:b320` | Repeat the complete cold-to-warm test with the final disconnect-callback revision |
| Warm chip identification | Final source built against Ubuntu 6.8.0-151-generic and its read-only register-2 probe returned status `01`, ID `11 52` | No further identification operation; operational startup is not enabled |
| Operational commands | Several request IDs and broad roles observed on hardware | Full setup-packet fields, payloads, return values and ordering |
| Startup | Register-2 chip identification and vendor GPIO timing sequence recovered statically | Exact GPIO operation semantics, pin mapping/polarity, physical reset edge and retry policy |
| Tuning | 56-entry channels 13–68 table recovered; routine selects within ±1 MHz and supplies values for selectors 5/6/7 | Reconcile the I²C-gate command sequence, USB request direction and capture fields |
| Streaming | Capture confirms 188-byte `0xC7` sync framing, 16-byte discontinuity and failed capability probe selecting the AES path | Recover the dynamic AES context inputs, decrypt packets and validate PAT/PMT/PES/adaptation fields |
| Linux DVB | Ubuntu 24.04.5 VM reports DVB core, DVB-USB v1/v2 and matching 6.8.0-151-generic headers | Verify the framework API/exported symbols against the target build tree, then integrate only after the operational path is validated |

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

## Firmware image and upload

The cold device enumerates as `1738:5211`; after firmware upload it is expected to re-enumerate as `1b80:b320`.

Static analysis of the KWorld loader identified this transfer layout:

| Segment | Request | Offset (`wValue`) | Length | `wIndex` |
|---:|---:|---:|---:|---:|
| 1 | `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| 2 | `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| 3 | `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| 4 | `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

The original x86 and x64 `AS11Loader.sys` files embed the same encrypted 16 KiB firmware payload. Offline extraction recovers the checked-in `firmware/ub320i.fw` with SHA-256 `46d0b61554f436516445a8afbc7114de434cc7d13a8bc964cb870d68c090967`. This verifies image provenance; it does not prove successful Linux initialization or reception.

To reproduce the extraction offline (no USB access), install `unzip` and the Python `cryptography` package, then run:

~~~bash
sudo apt install unzip python3-cryptography
unzip -p driver/Windows/Driver_UB320i_V1.09.10.26.091026.zip \\
  Data/x64/AS11Loader.sys > /tmp/AS11Loader.sys
python3 scripts/extract_firmware.py /tmp/AS11Loader.sys \\
  --output /tmp/ub320i-recovered.fw
sha256sum /tmp/ub320i-recovered.fw
~~~

The extractor validates the PE architecture, payload location/signature, adjacent `wIndex` marker and final SHA-256 before writing the output. The four firmware requests transfer 10,240 bytes from offsets `0x0000`, `0x2000`, `0x2800` and `0x3800`; the complete 16 KiB image is not sent as one contiguous transfer.

For the Linux upload, use the kernel module in [`kernel/`](kernel/README.md). Do not use the archived `0x90`/`0x91` operational prototype.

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

The out-of-tree kernel component is in [`kernel/`](kernel/README.md). It matches cold bootloader ID `1738:5211`, requests the verified `ub320i.fw`, and performs the four captured control-OUT transfers. On warm ID `1b80:b320`, it performs one captured read-only register-2 request (`0x17`). The DMA-safe upload path was exercised on the Ubuntu VM and completed all four segments; the final source revision (including the USB disconnect callback) was built with `W=1` against kernel `6.8.0-151-generic` and its warm-device probe returned status `01`, ID `11 52`. The final revision has not yet been repeated through a cold-to-warm cycle, so the disconnect callback's runtime path remains to be confirmed. No GPIO/I²C/bridge/pipe operations, tuning, bulk reads, decryption or DVB registration are implemented.

Build and installation instructions are in [kernel/README.md](kernel/README.md). **Binding the module to a cold device starts the firmware upload immediately**; binding to a warm device performs only the read-only chip-ID request. Do not treat this bring-up module as a working DVB receiver.

## Linux DVB integration

The previous Armbian target used kernel `5.4.125-legacy-sunxi64` and lacked the required TV/DVB support. The current Ubuntu 24.04.5 LTS x86_64 VM is a suitable development target: the inventory reports kernel `6.8.0-151-generic`, matching headers, DVB core, DVB-USB v1/v2 modules and working USB passthrough for the cold device.

The presence of `CONFIG_DVB_CORE` alone is not sufficient: the exact DVB-USB v2 framework API, matching kernel headers and exported symbols must still be checked against the target build tree.

The old kernel prototype is retained under `research/legacy/` as a disabled reference. It must not be built or loaded: it still contains the incorrect `0x90`/`0x91` protocol and provisional tuning/status/stream logic. Continue with the new firmware-loader component and implement the warm-device side as a fresh, evidence-backed driver; use DVB-USB v2 for adapter/frontend and stream integration only after the hardware operations and decrypted transport stream are validated.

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
├── kernel/
│   ├── Makefile
│   ├── README.md
│   └── ub320i_fw.c
├── docs/
│   ├── KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md
│   ├── LINUX-HOST-INVENTORY.md
│   ├── PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md
│   ├── PROTOCOL-STATUS.md
│   ├── TUNER-CHANNEL-TABLE-2026-11-29.md
│   ├── UBUNTU-24-INVENTORY-2026-11-29.md
│   ├── USBPCAP-ANALYSIS-2026-11-29.md
│   ├── WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md
│   └── WINDOWS-USBCAP-CAPTURE.md
├── firmware/
│   └── ub320i.fw
├── load_firmware.py
├── scripts/
│   ├── extract_firmware.py
│   ├── inspect_ub320i_capture.py
│   └── ubuntu-dvb-check.sh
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

The installed Presto! PVR 8.21.00 binaries identify the property-ID-9 application path. The driver mixes AES-128 final round keys derived from the selected AP key, the HPVR-generated PC key, and the device identity block from the existing capture. The PC-key generation formula is recovered, but its inputs are Windows-specific (volume serial, processor fields and Windows ProductId); no equivalent Linux input mapping is established. The active AP-key branch depends on the effective `NsDEV.ini` `[Test] DisableEncryption` setting, which was not included in the supplied application bundle. Neither value should be guessed or replaced with arbitrary Linux identifiers. See [the application analysis](docs/PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md) and [the property-ID-9 analysis](docs/KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md).

## Current acceptance criteria

The remaining work should be completed in evidence-backed kernel-driver stages:

1. Repeat the confirmed cold-to-warm firmware upload using the final disconnect-callback revision after a clean power-cycle; retain the observed firmware digest, four segment lengths and warm ID as the baseline.
2. Reconstruct the warm-device GPIO/startup state machine. Implement only operations whose request direction, setup fields, payload, response semantics and sequencing are established.
3. Resolve the demodulator-gate and tuner I²C transaction serialization for selectors 5/6/7, then implement channel tuning using the recovered 56-entry table.
4. Determine bridge and pipe/PID configuration and preserve the observed endpoint framing and packet boundaries.
5. Reproduce the type-0x11 AES context without exposing machine identifiers. The PC-key algorithm is known, but the Windows-derived input values, Linux key-provisioning strategy and `NsDEV.ini` AP-key selection remain open; do not use guessed replacements.
6. Validate the packet transform against the existing capture, then establish valid TS adaptation fields, continuity counters, PAT/PMT and PES before registering the DVB frontend and stream path through DVB-USB v2.

A successful firmware upload, descriptor enumeration, frontend registration or mocked test is not proof of reception. The project is not a working DVB tuner until a valid transport stream has been captured and checked.

## Licensing and vendor materials

- Repository support code follows the repository license.
- The firmware image is third-party material; the repository license does not grant redistribution rights.
- The original vendor Windows driver ZIP is retained as research material. Its binaries are proprietary and must not be executed as part of Linux bring-up; see the static analysis notes under `docs/`.
