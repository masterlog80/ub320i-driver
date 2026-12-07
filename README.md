# KWorld UB320-i (ASV5211) Linux USB research

> **Status: live one-seg reception verified on hardware (Ubuntu 24.04 VM, kernel 6.8, USB passthrough).** The module uploads the verified firmware, runs the captured startup, tunes channels with lock, and — behind explicit opt-in switches (`enable_startup`, `enable_dvb`, plus the AP key and session via sysfs) — streams a one-seg transport stream. The payload is scrambled with a one-byte XOR, not AES ([evidence](docs/PAYLOAD-XOR-SCRAMBLING-2026-12-03.md)), and decoding is verified by PSI CRC32 on every run. The chip sends no PAT; `tools/ub320i_capture` records a playable TS with a synthesized PAT (verified offline with ffmpeg on the Windows capture; a live recording is the next check). A pure-userspace pyusb tool for hosts without DVB support (`userspace/`, offline-verified, hardware run pending) exists for the ARMbian board. Still open: shutdown/restart robustness (one transient startup failure in seven loads), hardware PID filtering, the exact meaning of the `0x13 0xFFFF` arm step, and driver-side PAT synthesis. The earlier Python tuner and DVB-USB prototype used an incorrect operational register protocol and remain archived as disabled historical references.

The implementation strategy is **kernel-driver-first**, using the recovered vendor protocol as evidence, a custom ordered USB stream path, and the public Linux DVB-core APIs for eventual frontend/demux registration. The current kernel module schedules cold-bootloader firmware loading and upload on a dedicated unbound workqueue, allowing the USB probe callback to return promptly; after warm re-enumeration it performs one captured read-only chip-identification request. Disconnect synchronously drains the firmware worker, destroys its workqueue, and then releases its USB-device reference. It does not issue unverified operational commands.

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
| USB identity | Cold ID `1738:5211` and warm ID `1b80:b320` observed on Ubuntu; the latest module completed cold-to-warm re-enumeration on USB bus 002 | Further validation across other host controllers/kernels is optional |
| Firmware upload | Verified 16 KiB image; source-built module completed all four captured OUT transfers (10,240 bytes) and the tuner re-enumerated as `1b80:b320` on Ubuntu 24.04.5 / kernel `6.8.0-151-generic`. Firmware loading/upload now runs on a dedicated unbound workqueue; a physical reconnect after that change completed successfully without the previously observed `hub_event hogged CPU` warning in the supplied log | Broader kernel/host-controller coverage remains optional |
| Warm chip identification | Read-only register-2 probe returns status `01`, ID `11 52`, on Ubuntu 24.04.5 / kernel `6.8.0-151-generic`, both after initial bind and after firmware re-enumeration | Default probe stays read-only; opt-in startup remains disabled and unvalidated |
| Operational commands | DMA-safe GPIO/I²C helpers, captured type-0x11 startup flow, EEPROM read, type-0x11 session parameters, filter preparation, channel start/stop and register-0x40 run-bit helpers are implemented | Startup remains opt-in and unvalidated; GPIO pin roles/polarity and tuner/demodulator electrical behavior remain open |
| Startup | Exact two-stage GPIO/capability/secondary-helper control flow is mock-tested; captured helper runs include 19 `0xEE` writes and eight gated `0xC0` writes | Hardware validation; GPIO pin mapping/polarity; Windows state-byte mapping for final failure path |
| Tuning | 56-entry channels 13–68 table; three-register selector sequence; 22 captured I²C gate-open/write/close triplets | Device identities behind encoded address bytes `EE`/`C0`, electrical I²C behavior, demodulator lock checks and Linux hardware validation |
| Streaming | Dormant runtime composes ordered USB URBs, type-0x11 framing/AES, EEPROM-derived device input, explicit-AP-key/CSPRNG-backed session input, captured `0x13` parameters, filter/channel lifecycle, TS validation/monitoring and DVB software demux; shared feed-owner lifecycle and 32-PID software aggregation are implemented | Effective AP-key profile acceptance, Windows request ordering, hardware startup/tuning, all-PID output, live decrypted MPEG-TS validation and production callback/teardown validation; no hardware PID-table writer is connected |
| Linux DVB | Frontend/adapter/demux composition, explicit-AP-key and CSPRNG-session registration APIs, managed first/last-feed owner, and software PID aggregation compile against target headers | No probe registration or production stream callbacks; no hardware PID-table writes. Full-TS output, empty-table/wildcard semantics and physical session acceptance remain unverified |

A first Windows USBPcap session was collected on 2026-11-29. It confirms the four firmware OUT transfers, warm-device enumeration, vendor control traffic and sustained reads from endpoint `0x81`. The user confirmed that the official KWorld application displayed actual live, moving TV video during this capture. This is the successful Windows reference session, not a Linux reception test. The capture confirms the vendor `0xC7` record marker at 188-byte spacing, except for one 16-byte discontinuity. The `bRequest=0x02` capability probe returned `00 11` on all 20 index-0 attempts; because the driver expects a leading `01`, the type-0x11 branch is selected (its payload turned out to be XOR-scrambled, not AES; see the banner above). The 58-byte `0x0C` response is now identified as a status-prefixed EEPROM payload; its VID/PID/padding fields feed the device-information AES block. A candidate normal/default AP key was recovered from the vendor DLL, but the effective HPVR `NsDEV.ini` profile path is still unconfirmed. The Windows PC/session input is machine-derived; Linux has an explicit CSPRNG-backed alternative, but physical acceptance remains unvalidated. The candidate key is retained only as a synthetic KAT fixture, not as a production runtime default. The captured `0x13` sequence supplies the dynamic parameters used by the stream runtime. A live decoded Linux stream has since been verified on hardware (PSI CRC32 valid; see the banner). Details are in [the capture analysis](docs/USBPCAP-ANALYSIS-2026-11-29.md), [the crypto/session analysis](docs/PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md), and [the EEPROM/protocol status](docs/PROTOCOL-STATUS.md). See [the Windows capture guide](docs/WINDOWS-USBCAP-CAPTURE.md) for repeat captures.

The original KWorld Windows driver archive is present under `driver/Windows/`. Its package layout, x86/x64 driver identities, BDA filter declarations, binary hashes, firmware extraction and transfer path are documented in [the static driver analysis](docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md). The binaries were inspected statically only; none were executed.


### Asynchronous firmware-upload hardware check (2026-12-01)

After the cold-probe work was moved to a dedicated unbound workqueue, a physical reconnect confirmed the complete cold-to-warm sequence:

- Cold bootloader `1738:5211` was detected and probe logged that firmware upload was scheduled.
- The worker uploaded all four captured firmware segments (10,240 bytes).
- The device re-enumerated as `1b80:b320`.
- Warm chip identification returned `status=01, id=1152` (ASV5211 type `0x11`).
- The read-only EEPROM identity check passed.
- The read-only capability diagnostic returned the captured unsupported response `status=00 value=11` on all ten attempts, with complete USB responses.
- The supplied reconnect log contained no `workqueue: hub_event hogged CPU` warning.

This validates the asynchronous cold firmware path on the tested host. The absence of the warning in this reconnect is encouraging evidence that moving firmware I/O out of the USB hub-event callback addressed the earlier delay; it does not prove that the warning can never occur on other reconnects, kernels or host controllers. Startup remained disabled, and no GPIO/I2C writes, tuner initialization, channel lock, bulk streaming, decryption or TV reception were attempted.

## Read-only EEPROM configuration cache

The warm-device driver reads the captured 58-byte EEPROM response with the
vendor-IN request `0x0C` by default. It validates the response status, EEPROM
magic and warm-device VID/PID before caching the configuration in kernel
memory. Temporary buffers and the cached configuration are wiped on
disconnect; EEPROM bytes and derived device-information bytes are never
printed or exposed through sysfs.

This read-only operation does not initialize GPIO, write I²C registers,
program the tuner, send request `0x13`, start a channel or submit bulk URBs.
Disable it at module load with `readonly_config_probe=0` if required. The
validated configuration is used by the explicit software-only session
preparation interface; it is not proof that the generated session is accepted
by the receiver.


## Operational protocol findings

The x64 vendor BDA driver now provides additional static details for several request families. These remain **reverse-engineering findings**, not permission to issue experimental commands; see [the full disassembly notes](docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

| Request | Observed role |
|---|---|
| `0x17` | Register-2 read; warm chip ID `11 52` identifies ASV5211 type `0x11` |
| `0x02`, `0x03`, `0x14` | Vendor-IN I²C read, write and write-without-STOP; tuner writes use the `EE:02` gate-like open/write/close wrapper around address byte `C0` |
| `0x08` | Masked GPIO update; low byte is value, high byte is mask (cross-model ASV5211 corroboration), one-byte raw readback |
| `0x04`, `0x05` | Per-channel filter-register read/write; `0x40` is filter control and `0x41+` includes filter words (cross-model ASV5211 corroboration) |
| `0x06`, `0x07` | Per-channel firmware stream start/stop; channel 0 maps to bulk endpoint `0x81` in the capture |
| `0x09` | Per-channel filter reset; captured `wValue=0x0100` is channel 0, mode 1 (cross-model ASV5211 corroboration) |
| `0x0A` | Opaque one-byte query used by a property-read path and type-0x11 initialization; response meaning unknown |
| `0x12` | Opaque one-byte request on a conditional type-0x11 path; response not interpreted by the caller |
| `0x13` | Initialization parameter operation; captured 16-entry sequence and four repeated `391E` calls exactly match the vendor's dynamic runtime array |

Other commands exist and have not been fully catalogued. Requests `0x0A` and `0x12` are opaque one-byte vendor-IN operations; their exact call sites and conditional behavior are documented in [the request analysis](docs/OPAQUE-STATUS-REQUESTS-0A-12-ANALYSIS-2026-11-30.md). The `0x13` runtime initialization array matches the vendor's dynamic sequence. The `0x14` setup fields and its role in the gate-like open/write/close pattern are reconstructed; the physical identity and electrical function of the gated device remain unverified.

### Important distinction in the Windows disassembly notes

The Windows BDA driver uses URB function `0x17` (`URB_FUNCTION_VENDOR_DEVICE`) for vendor control transfers; this is not the USB setup packet's `bRequest`. The x64 `bRequest=0x14` builder first clears `wIndex`, then copies caller data starting at the low index byte. In the captured mode-4 path, caller routine `0x1A8E8` supplies a one-byte buffer containing `0x01`, giving `wValue=0x02EE`, `wIndex=0x0001`, and `wLength=2`; the x86 builder has the same layout. The installed SYS hash (`c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8`) exactly matches the package x64 SYS. The same driver uses `bRequest=0x17` for a register-read helper.

See [protocol status](docs/PROTOCOL-STATUS.md) for the evidence boundary and unresolved details.

## Tuner programming

Tuning is not a 32-bit frequency write to a guessed bridge register.

The tuner path is now reconstructed from the KWorld x64 caller and the USBPcap capture. For device index zero, every register write is bracketed by `0x14` (encoded address byte `EE`, register `02`, data `01`), a `0x03` write to encoded address byte `C0`, then `0x03` clearing `EE:02` to `00`. The capture contains 22 complete triplets. The vendor control transfers are USB IN; downstream I²C write bytes are encoded in setup `wIndex`, not sent as a USB OUT payload.

The recovered 56-record table is documented in [TUNER-CHANNEL-TABLE-2026-11-29.md](docs/TUNER-CHANNEL-TABLE-2026-11-29.md). It maps channels 13–68 to 473000–803000 kHz and supplies tuner-register values for selectors 5/6/7. Captured values match channels 13, 22 and 24 exactly. The encoded address bytes `EE` and `C0` have not been converted into claimed physical 7-bit addresses, and the electrical I²C waveform has not been measured.

## Startup and device identification

The x64 driver uses vendor-IN GPIO request `0x08` as a masked update: the low byte of `wValue` is the GPIO value and the high byte is the mask (corroborated by another ASV5211 implementation). For the captured type-`0x11`, device-index-zero path the pulse group is `0x10FF/0x1000/0x10FF` with 50 ms waits; raw replies are `F7/E7/F7`. The startup control flow now models the initial GPIO phase, capability probe, conditional secondary-helper retry and GPIO fallback. The capture shows three helper invocations across two top-level runs: one aborts after ten failed `EE:01=01` attempts; the recovery invocation succeeds on attempt five; the next top-level run succeeds on attempt ten. Both successful runs complete 19 writes to `0xEE` and eight gate-wrapped writes to `0xC0`. The capability probe's twenty responses are `00 11`, which is a protocol-level mismatch, not a USB transfer failure. The `0x13` parameter sequence has a separate mockable API requiring the dynamic per-device high-byte array; that array is not hard-coded from the capture and is not invoked by the main startup routine. GPIO pin mapping, polarity and reset edge remain unknown. The separate `0xFBxx` operations are the AVStream `KSDEVICE` SetPower callback, not normal startup. See [the GPIO reconstruction](docs/GPIO-STARTUP-RECONSTRUCTION-2026-11-30.md) and [the startup-helper and power-callback reconstruction](docs/STARTUP-HELPER-AND-POWER-CALLBACK-RECONSTRUCTION-2026-11-30.md).

The old prototype's writes labelled “hardware reset” were sent through an unverified register interface. They are not a substitute for the actual hardware startup sequence.

## USB endpoints and streaming

The independent ASV5211 implementation maps stream channel 0 to bulk-IN endpoint `0x81` and channel 1 to `0x82`; it identifies requests `0x06`/`0x07` as per-channel firmware stream start/stop. The UB320-i capture uses channel 0 (`wValue=0`) and only endpoint `0x81`. Register `0x40` is corroborated as the channel-filter control register: bits 0–1 enable TS input, bit 2 carries reset mode, and bit 3 runs the filter. The capture's `0x04 → 0x07 → 0x0F` progression matches those meanings. Note the order differs from the inspected PLEX implementation: KWorld sends `0x06` and 155 μs later sets bit 3; the PLEX code sets bit 3 before `0x06`. Preserve the KWorld ordering for this device. The external implementation targets PLEX boards with different frontends, so only the bridge/filter semantics are cross-checked; no PLEX tuner, demodulator or rate-converter assumptions are carried over.

The reconstructed host-reader allocator uses eight transfer contexts with a
`0x0FA0`-byte buffer size. An offline lifecycle model tests allocation,
initial submission, per-slot completion re-submission, failure rollback and
reverse-order teardown.

A separate dormant Linux usbcore adapter allocates eight URBs and
DMA-coherent transfer buffers for endpoint `0x81`. Each completion stages
bytes with the sequence assigned at URB submission. A shared drain worker
consumes only the next expected sequence, preserving chunk order even if
completion callbacks run concurrently or arrive out of order. Empty
completions retain their sequence position. The consumer callback runs in
process/workqueue context, and a slot is re-submitted only after its staged
data has been consumed. Shutdown prevents re-arming, kills URBs and cancels
the drain worker before freeing buffers.

The adapter and worker are compile-checked but remain disconnected from
probe/startup/disconnect. No request `0x06`/`0x07`, filter-run change, live
USB streaming or DVB registration is enabled by this code.

The dormant `ub320i_stream_runtime.h` composes the ordered bulk-URB
adapter with the type-0x11 framer, mode-aware copy/AES pipeline and validated TS sink:
USB chunks -> ordered drain -> vendor-record framing -> sync normalization -> selected copy/AES transform ->
188-byte TS validation/accounting -> caller-owned consumer.

Runtime initialization now exposes only explicit-key forms: a
deterministic helper accepting AP/PC keys and the 58-byte status-prefixed
EEPROM response, and a CSPRNG-backed helper accepting an explicitly supplied
AP key and EEPROM response. The convenience runtime initializers that silently
selected the candidate normal/default AP key have been removed. The parser
validates status, EEPROM magic and warm VID/PID before extracting the three
extension fields used by Windows. The random input is wiped immediately
after session derivation. The candidate-key derivation remains confined to
the CPU-only known-answer test; it is not an operational runtime option.

The explicit `ub320i_stream_device_start()` operation performs the captured
sequence: dynamic `0x13` parameters, channel-zero filter preparation, host
reader start, request `0x06`, then filter-run enable. Stop sends `0x07`
before stopping the host reader. Neither is called from probe or disconnect.
The unvalidated built-in DVB software-feed registration shortcut has been
removed; DVB registration remains an explicit-key, caller-controlled
integration and is not called from probe.

The older `ub320i_bulk_pipeline.h` remains a separately tested raw
record/framer adapter and is not the runtime's AES path. No live hardware
streaming or decrypted MPEG-TS validation is claimed.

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

The out-of-tree kernel component is in [`kernel/`](kernel/README.md). It matches cold bootloader ID `1738:5211`, requests the verified `ub320i.fw`, and performs the four captured control-OUT transfers on a dedicated workqueue. The cold interface exposes `firmware_status` and a privileged `firmware_retry` trigger for failed uploads. On warm ID `1b80:b320`, it performs the captured read-only register-2 request (`0x17`) and, by default, validates/caches the read-only EEPROM configuration (`0x0C`). The GPIO/I²C startup state machine remains disabled; `enable_startup` defaults to `false` and is read-only at module load. When explicitly enabled, the warm-device worker runs the reconstructed GPIO/capability/conditional-helper recovery segment, which remains unvalidated on physical hardware. The warm interface exposes root-only `ap_key` and `session` sysfs controls: AP-key bytes are obtained from a kernel `logon` key and used only in temporary memory for CSPRNG-backed software-session derivation; derived session state is wiped on clear/disconnect. The managed DVB API can transfer that prepared session into the stream runtime and connect first/last-feed callbacks to the stream-device lifecycle, but it has no probe/sysfs caller. Registration requires validated GPIO/secondary startup, tuner/demodulator initialization and PID-table prerequisites. There are no production DVB registrations or hardware PID-table writes. Live bulk-stream validation and decrypted TS reception remain incomplete.

From the repository root, the kernel module can be built, tested and installed with:

```bash
# Build the out-of-tree modules against the running kernel
make kernel W=1

# Run the host-side regression suite
make test

# Install the module and firmware (requires root)
sudo make install

# Refresh module dependencies
sudo depmod -a
```

The equivalent direct kernel commands are `make -C kernel W=1` and
`sudo make -C kernel install`. The top-level `make` command remains the
userspace research setup/help target; it does not build the kernel module.
The top-level `install` target delegates to the kernel Makefile.

**Binding the module to a cold device starts the firmware upload immediately**;
the cold interface exposes upload status and retry after failure. Binding to a
warm device performs read-only chip identification and EEPROM validation by
default. Neither path starts tuner or DVB streaming. Do not treat this
bring-up module as a working DVB receiver.

## Offline MPEG-TS validation

After the vendor record transform and the documented sync-byte normalization,
save the resulting 188-byte packets as a raw binary file and inspect it with:

```bash
python3 scripts/inspect_ub320i_ts.py /path/to/transformed-stream.ts --normalize-c7
```

The checker validates packet alignment and sync bytes, parses adaptation-field
bounds and per-PID continuity counters, checks PSI CRCs, extracts PAT program
to PMT-PID mappings and PMT elementary-stream entries, and counts PES start
packets. Use `--json` for machine-readable output. It does not decrypt data,
infer a missing key, repair malformed packets, or claim reception based only
on a passing synthetic test. Its input must already be the output of the
captured AES transform; `--normalize-c7` only applies the separately
reconstructed `C7 -> 47` sync-bit operation.

## Linux DVB integration

The previous Armbian target used kernel `5.4.125-legacy-sunxi64` and lacked the required TV/DVB support. The current Ubuntu 24.04.5 LTS x86_64 VM is a suitable development target: the inventory reports kernel `6.8.0-151-generic`, matching headers, DVB core, DVB-USB v1/v2 modules and working USB passthrough for the cold device.

The public DVB-core frontend/demux APIs and exported symbols are checked against the target build. DVB-USB v2's driver header is internal under `drivers/media/usb/dvb-usb-v2`, and its generic completion callback runs in URB completion context; the UB320-i's ordered process-context decrypt path therefore uses its own USB adapter and public DVB-core APIs.

The old kernel prototype is retained under `research/legacy/` as a disabled reference. It must not be built or loaded: it still contains the incorrect `0x90`/`0x91` protocol and provisional tuning/status/stream logic. Continue with the new firmware-loader component and implement the warm-device side as a fresh, evidence-backed driver; use public DVB-core APIs for frontend/demux registration and the existing custom ordered USB adapter for streaming, only after hardware operations and decrypted transport-stream output are validated.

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
│   ├── ub320i_fw.c
│   ├── ub320i_protocol.h
│   ├── ub320i_transport.h
│   └── ub320i_startup.h
├── docs/
│   ├── KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md
│   ├── LINUX-HOST-INVENTORY.md
│   ├── PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md
│   ├── PROTOCOL-STATUS.md
│   ├── STARTUP-HELPER-AND-POWER-CALLBACK-RECONSTRUCTION-2026-11-30.md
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
├── tests/
│   ├── Makefile
│   ├── test_ub320i_protocol.c
│   ├── test_ub320i_transport.c
│   └── test_ub320i_startup.c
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

1. **Complete:** the current source-built module passed a cold-to-warm test after a physical disconnect/reconnect on Ubuntu 24.04.5 / kernel `6.8.0-151-generic`. The passive observer saw cold `1738:5211` then warm `1b80:b320` on the same USB bus. Kernel logs confirmed four firmware segments / 10,240 bytes, followed by warm chip ID `11 52`. The installed and freshly built module `srcversion` values matched (`34C23163BD826459D987FAE`); `enable_startup` remained `N.
2. Reconstruct the warm-device GPIO/startup state machine. Implement only operations whose request direction, setup fields, payload, response semantics and sequencing are established.
3. Resolve the demodulator-gate and tuner I²C transaction serialization for selectors 5/6/7, then implement channel tuning using the recovered 56-entry table.
4. Determine bridge and pipe/PID configuration and preserve the observed endpoint framing and packet boundaries.
5. Reproduce the type-0x11 AES context without exposing machine identifiers. The Linux driver now has an opt-in logon-key provisioning interface and a CSPRNG-backed PC/session-key path. The effective `NsDEV.ini` AP-key selection and physical acceptance of the Linux-generated session remain unverified; do not use guessed replacements.
6. Validate full-PID transport output and the decrypted packet transform against a live capture: TS adaptation fields, continuity counters, PAT/PMT and PES. A software first/last-feed owner and 32-entry PID aggregation helper now exist, but no hardware PID-table writer is connected because unused-slot, wildcard and empty-table semantics remain unknown. Keep device callbacks and DVB registration dormant until full-TS output, session acceptance and teardown behavior are validated.

A successful firmware upload, descriptor enumeration, frontend registration or mocked test is not proof of reception. The project is not a working DVB tuner until a valid transport stream has been captured and checked.

## Licensing and vendor materials

- Repository support code follows the repository license.
- The firmware image is third-party material; the repository license does not grant redistribution rights.
- The original vendor Windows driver ZIP is retained as research material. Its binaries are proprietary and must not be executed as part of Linux bring-up; see the static analysis notes under `docs/`.


The MPEG-TS packet parser, per-PID continuity monitor and validated downstream
sink are now composed into the dormant type-0x11 stream runtime. The runtime
does not register or feed a DVB demux, and its decrypted output has not yet
been proven to be valid MPEG-TS on a live UB320-i session. Repeated continuity
counters are reported as ambiguous; the monitor does not retain prior packets
to prove byte-identical duplicates.


## Optional read-only capability diagnostic

The warm-device module also offers `readonly_capability_probe=1`, a
separate opt-in diagnostic for the captured vendor-IN request `0x02`
(address byte `0x5A`, register `0x09`). It repeats the read up to ten
times and logs only the two-byte status/value response and attempt count.
The known capture and a physical UB320-i test both returned
`status=00 value=11` on all ten attempts with complete USB responses.
Status `00` is a protocol-level unsupported result, not a USB transfer
failure. The diagnostic sends no GPIO, I2C-write, tuner, bridge, filter or
streaming commands and is disabled by default. See [kernel bring-up
notes](kernel/README.md#optional-read-only-capability-diagnostic) for the
test procedure and hardware-validation record.
