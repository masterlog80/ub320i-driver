# UB320-i operational protocol status

This file records observed behavior without pretending that request numbers alone define complete USB operations.

## Device identity

| State | USB ID | Evidence |
|---|---|---|
| Cold / bootloader | `1738:5211` | Vendor INF/configuration |
| Warm / firmware-loaded | `1b80:b320` | Vendor INF/configuration |

The checked-in image is 0x4000 bytes and its provenance is **verified** against both original vendor loader binaries. The x64 and x86 `AS11Loader.sys` files contain the same encoded 16 KiB payload in `.data`; subtracting one from each stored byte and AES-128-ECB decrypting with key `277883a707d748ed8e12abfb89ccbd77` recovers byte-identical images with SHA-256 `46d0b61554f436516445a8aafbc7114de434cc7d13a8bc964cb870d68c090967`, matching the checked-in file. See [the extractor](../scripts/extract_firmware.py) and [the static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md). The loader's separate marker/hash routine for its self-image remains unresolved. The first Windows USBPcap session (2026-11-29) captured all four firmware OUT transfers with successful completion; see [capture analysis](USBPCAP-ANALYSIS-2026-11-29.md). The cold device descriptor itself was not captured before those transfers.

## Operational command families

The following roles were reported from direct UB320-i hardware investigation:

| Request ID | Reported role | Missing details |
|---|---|---|
| `0x17` | Register-read helper | Vendor IN; `wValue` is an 8-bit register selector, `wIndex=0`, `wLength=1+data length`; helper drops the first response byte. Register-2 response `16 52` selects device type `0x16`; an alternate response such as the capture's `11 52` selects type `0x11` and a different stream path. |
| `0x02` | I²C read | Vendor IN; `wValue=(register << 8) | address byte`, caller-supplied `wIndex` (zero for the captured reads), `wLength=read length+1`. The Linux `ub320i_transport_i2c_read_retry()` helper retries an individual read up to 10 attempts with 10 ms gaps, requires a complete response with leading status `01`, and copies following bytes only on success. A separate one-shot helper is used inside the startup capability probe's own outer retry loop. The helper is host-tested and remains uncalled from probe/startup. Captured reads from address byte `EE` return `01` plus register data. The separate capability read `wValue=095A` returned `00 11` on all 20 attempts, so its status check fails and the type-0x11 alternate stream path is selected. |
| `0x03` | I²C write | Vendor IN; `wValue=(register << 8) | address byte`, `wIndex` carries 1–2 write-data bytes (low byte first), `wLength=data length+1`. KWorld helper `0x11630` copies caller bytes into `wIndex` after zero-initializing it and requires leading response status `01`. Capture examples include `c0 03 ee 01 01 00 02 00` and the tuner-address-byte `C0` register sequence. The independent ASV5211 builder corroborates the field encoding. See [I²C read/write reconstruction](I2C-READ-WRITE-RECONSTRUCTION-2026-11-30.md). |
| `0x08` | GPIO masked update | Vendor IN, `wIndex=0`, `wLength=1`; the KWorld helper builds `wValue` from two caller bytes and caches the one-byte reply. An independent ASV5211 implementation corroborates low byte = value, high byte = mask (`wValue=(mask << 8) | value`). This is strong encoding evidence, not proof of UB320-i pin mapping, electrical polarity, or reset role; the response byte is not a universal success status. See [GPIO startup reconstruction](GPIO-STARTUP-RECONSTRUCTION-2026-11-30.md). |
| `0x04` | Channel-filter register read | Vendor IN; `wValue` low byte = register, `wIndex=0`, `wLength=read length+1`; status-prefixed response. The captured `0x40` reads return `04`, `07` or `0F`. An independent ASV5211 implementation identifies `0x40` as the channel-filter control register and `0x00–0x3F` as its PID table. |
| `0x05` | Channel-filter register write | Vendor IN; `wValue` low byte = register, high byte = first write byte; remaining bytes are packed low-first into `wIndex`; `wLength=data length+1`. `0x40` is the channel-filter control register; bits `0–1` enable TS input, bit `2` is reset mode, and bit `3` runs the filter (independent ASV5211 cross-check). Registers `0x41`/`0x43` are filter words; the UB320-i's reason for writing `0x1FFF` remains board-specific and unresolved. |
| `0x06` | Firmware stream-channel start | Vendor IN; `wValue` low byte = channel index, `wIndex=0`, `wLength=1`; one-byte response `01`. KWorld invokes it after allocating eight `0xFA0`-byte host resources; the capture has `wValue=0`, endpoint `0x81`, and a register-`0x40` run-bit update 155 μs later. Independent ASV5211 code identifies it as channel start (channel 0 maps to `0x81`, channel 1 to `0x82`), but its PLEX startup sets the run bit before `0x06`; preserve the KWorld order for UB320-i. |
| `0x07` | Firmware stream-channel stop | Same one-byte vendor-IN shape; `wValue` is channel index. KWorld calls it before host stream-resource cleanup; the capture has three channel-zero requests during the 17:55:30.648–17:55:31.134 JST shutdown cluster. Independent ASV5211 code identifies it as channel stop, not a USB endpoint-halt request. |
| `0x09` | Channel-filter reset | Vendor IN; `wValue=(mode << 8) | channel`, `wIndex=0`, one-byte response. The nine captured requests use `0x0100` (channel 0, mode 1), matching an independent ASV5211 filter-reset implementation and the bit-2 reset-mode field in register `0x40`. The exact full-filter save/restore behavior of the UB320-i remains unverified. |
| `0x0A` | Opaque one-byte state query | Vendor IN; `wValue=0`, `wIndex=0`, `wLength=1`. Property caller forwards raw byte; type-`0x11` init folds transfer status/byte into `+0x6D0` and `+0x684`. `+0x6D0` affects transfer-error handling (`0x1000` length fallback on `STATUS_INVALID_PARAMETER` when field is not 1); `+0x684` bypasses the PID-list writer when 1 and selects a state-2 buffer-search offset. The separate PID-list precondition `+0x680` is allocated as 0 and set to 1 unconditionally at VA `0x1698D`; parent flag `+0x688` is cleared at `0x16994`. The captured successful response `01` leaves `+0x684=1`, bypassing PID-table writes, but does not prove all-PID output. No semantic names are established; these fields are not tuner-lock/readiness indicators. |
| `0x0C` | Status-prefixed EEPROM read | Vendor IN `C0 0C 00 00 00 00 3A 00`, 58-byte response: status `01` plus a 57-byte EEPROM payload beginning `AE 36`, VID `1B80`, PID `B320`, identity strings, padding and flag. Windows copies the complete response at extension `+0x5E0`; crypto input fields are response offsets 49–56 (`+0x611`, eight bytes), 3–4 (`+0x5E3`, VID), and 5–6 (`+0x5E5`, PID). The Linux parser validates status, magic and warm VID/PID before deriving the 16-byte device-information input. The read-only helper remains uncalled from probe. |
| `0x12` | Opaque conditional type-`0x11` control request | Vendor IN; captured `wValue=0`, `wIndex=0`, `wLength=1`, response `01` (two captures). The only identified x64 call site is VA `0x16A9D`, reached on the type-`0x11` branch when capability flag `+0x4736A` is zero (the call is skipped when the flag equals `1`). The flag is set to `1` when the `0x02` capability helper succeeds and `0` when it fails. The immediate caller does not inspect the returned data byte; device-side semantics remain unknown. |
| `0x13` | Type-0x11 dynamic parameter write | Vendor IN, `wIndex=0`, `wLength=1`; first 16 writes encode bit-reversed mixed-seed bytes and bit-reversed index values, followed by four repetitions of the final parameter. All 20 captured replies are `01`. Later `wValue=FFFF`/`00FF` requests are not included in the Linux helper because their purpose is not yet established. The helper applies the captured 30 ms initial delay and retries each
parameter up to 10 attempts with 10 ms between failures; it stops if an
operation exhausts its retry budget. The helper is dormant. |
| `0x14` | I²C write without STOP; gate-open phase | Vendor IN. KWorld wrapper at VA `0x1A8E8` writes `1` to encoded address byte `0xEE`, register `0x02`, using mode 4; builder VA `0x15E78` produces `wValue=0x02EE`, `wIndex=0x0001`, `wLength=2`. This exactly matches the independent ASV5211 `I2cWriteNoStop` format. In all 22 capture cases it immediately precedes a `0x03` write to `0xC0`, then a `0x03` write of `0` to `0xEE:0x02`; this strongly supports a gate/repeater-enable pattern. See [I²C gate and tuner-write reconstruction](I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md). |

For device index zero, the vendor helper at VA `0x1A8E8` brackets each tuner write to encoded address byte `0xC0` with `0x14` (`0xEE:0x02 = 1`, no STOP) and `0x03` (`0xEE:0x02 = 0`). The frequency-selection routine at VA `0x1A78C` uses this wrapper for selectors 5/6/7; the capture's values match channel-table entries for channels 13, 22 and 24. See [I²C gate and tuner-write reconstruction](I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md).

The `0x04`/`0x05` register interface and the `0x06`/`0x07` stream-resource lifecycle are reconstructed in [bridge and stream control](BRIDGE-STREAM-CONTROL-RECONSTRUCTION-2026-11-30.md).

Requests `0x0A` and `0x12` have opaque one-byte response/control roles; see [opaque status-request analysis](OPAQUE-STATUS-REQUESTS-0A-12-ANALYSIS-2026-11-30.md). Do not assign them a lock, reset or power meaning based only on their return byte.

Other command IDs exist and are not fully catalogued. Do not send arbitrary values to unknown requests.

## Shared type-0x11 capability flag

The read-only capability request and three later code paths share one
per-device flag at offset `+0x4736A`:

1. The capability helper at VA `0x1A648`, called from VA `0x1678B`, reads
   `0x02` with `wValue=0x095A`, `wIndex=0`, and `wLength=2` for channel
   zero. It accepts the reply only when the leading status byte is `0x01`.
   The caller stores flag `1` on helper success and `0` on failure.
2. The type-`0x11` request-`0x12` call at VA `0x16A9D` is issued when the
   flag is `0`; the caller skips it only when the flag equals `1`. Its
   returned byte remains uninterpreted.
3. The type-`0x11` parameter routine at VA `0x19033` uses the same flag:
   when it is `0`, it executes the 16-entry dynamic `0x13` parameter loop;
   the four trailing low-byte-`0x1E` writes are issued afterward in the
   type-`0x11` path.
4. The packet routine uses the flag to select its transform: `1` chooses
   byte-for-byte record copying; `0` selects the alternate `0xC7` sync
   normalization and AES record transform.

The supplied USBPcap capability replies are all `00 11`. The USB transfer
completes, but the helper rejects the leading status byte `0x00`, so the flag
remains `0`. This explains why the capture contains the conditional
request-`0x12` operations, the full 16-entry `0x13` vector, and the
alternate AES record path. It is a protocol-level status mismatch, not a USB
transport failure. The separate `0x0A` byte is returned/stored by its own
caller and has not been shown to set this capability flag.

## Windows URB observation: keep two fields distinct

The original loader and the operational BDA driver both use Windows URB function `0x17` (`URB_FUNCTION_VENDOR_DEVICE`); this is not the USB setup packet's `bRequest`. The operational BDA driver's shared x64 helper at VA `0x10FC0` sets `TransferFlags=1` (vendor IN) and copies the request descriptor unchanged. The x64 `bRequest=0x14` builder at VA `0x15E78` initially clears `wIndex`, but then copies caller data starting at the low byte of `wIndex`. In the captured mode-4 path, caller routine VA `0x1A8E8` supplies a one-byte buffer containing `0x01` through retry wrapper VA `0x1A5B8`; this yields `wValue=0x02EE`, `wIndex=0x0001`, `wLength=2`, matching the capture. The x86 builder at VA `0x11574` has the same copy layout. The installed SYS SHA-256 `c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8` exactly matches the x64 SYS in the supplied ZIP. See [the Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

## Startup

Required behavior reported from hardware:

1. Hardware reset pulse.
2. Delays between startup operations.
3. Retry handling.
4. Chip-ID read and validation.

One x64 code path reads register `2` using `bRequest=0x17`. Bytes `16 52` select type `0x16`; another response (the capture reports `11 52`) selects type `0x11`, sets the alternate-stream flag and follows a different GPIO/stream path. The capture's `11 52` response is therefore consistent with the driver's type-`0x11` fallback branch. The main startup routine at VA `0x164DC` first performs the index-zero mode-nonzero GPIO pair (`0x0C00`, 80 ms, `0xF4F4`, 100 ms) and type-`0x11` pulse sequence `0x10FF/0x1000/0x10FF` with 50 ms waits. The captured raw replies are `F7/E7/F7`. It then runs the `bRequest=0x02`, `wValue=0x095A` capability probe ten times; the USB transactions complete, but every response is `00 11`, so the expected leading status `01` is absent and capability remains false. The first call to secondary helper `0x1A6C4` follows. If that call fails, the main routine executes mode zero (`0x0400`, 30 ms, `0xF000`), GPIO `0x0808`, a 200 ms wait, mode nonzero again, and calls the helper a second time. If the first helper call succeeds, this fallback block is skipped. The capture shows three helper invocations across two top-level initialization runs: the first aborts after ten failed attempts to write `EE:01=01`; the recovery call succeeds after four failures and a fifth successful attempt; the second top-level run succeeds on attempt ten. Both complete invocations send all 19 `0xEE` writes and eight gate-wrapped `0xC0` writes. Individual operations use a 10-attempt, 10 ms retry wrapper; a failed operation aborts its current group rather than replaying it. If the second helper call fails, the Windows routine runs mode zero again and can conditionally issue `0x0808` plus a 1-second wait based on state bits at extension offset `+0x619`; Linux has no verified source for that state byte. Separately, VA `0x13240` is registered as the AVStream `KSDEVICE` SetPower callback; its conditional `0xFBxx` GPIO updates and the captured `0xFB07`/reply `07` are Windows power-state handling, not part of normal startup. The UB320-i GPIO pin-to-function mapping, electrical polarity and physical reset edge remain unresolved. See [GPIO startup reconstruction](GPIO-STARTUP-RECONSTRUCTION-2026-11-30.md) and [startup-helper and power-callback reconstruction](STARTUP-HELPER-AND-POWER-CALLBACK-RECONSTRUCTION-2026-11-30.md).

The previous Python and C prototypes' writes labelled reset are not the hardware reset sequence: they used the unverified `0x90`/`0x91` register interface.

## Tuning

Reported sequence:

1. Open the demodulator's I²C gate.
2. Issue three tuner I²C writes.
3. Use values selected from a 56-entry table.
4. Complete the demodulator/tuner sequence and verify lock.

Recovered from the original x86/x64 KWorld driver: a 56-entry channel table for channels 13–68, center frequencies 473000–803000 kHz in 6 MHz steps, plus two channel-specific bytes per entry. The frequency-selection routine accepts ±1000 kHz and invokes a three-register helper sequence using selectors 5, 6 and 7 (selector 5 uses constant `0x70`; selectors 6/7 use the table bytes). See [the recovered table](TUNER-CHANNEL-TABLE-2026-11-29.md).

Still missing: confirmed tuner/demodulator I²C addresses, gate control semantics, exact on-wire data direction and payload encoding, and lock register interpretation. The shared control helper is vendor IN; do not treat its prefilled transfer buffer as a proven OUT payload.

## Endpoints and pipes

The warm device has two bulk IN endpoints: `0x81` and `0x82`. Neither is a status endpoint by assumption. The bridge exposes per-PID pipe behavior, with separate pipe start and stop commands.

The 2026-11-29 session confirms the warm configuration has bulk IN endpoints `0x81` and `0x82`; only `0x81` was used. A `bRequest=0x06`, value/index zero, one-byte response (`01`) immediately precedes the sustained `0x81` read sequence; three similar `bRequest=0x07` calls occur during teardown. The raw endpoint data has `0xC7` at every 188-byte packet boundary except for one 16-byte discontinuity at raw offset `2,369,928` (inside a 4096-byte completion, local offset 392). Omitting that 16-byte block for diagnostic re-alignment gives 18,856 complete candidate packets plus 144 tail bytes, all with `0xC7` sync. The 20 index-0 capability probes (`bRequest=0x02`, `wValue=0x095A`) all return `00 11`; this fails the driver's expected leading status byte `01` and selects the type-0x11 alternate AES branch. Header checks after `0xC7` to `0x47` normalization show no TEI, but 85 adaptation-field-length violations, no PID-0/PAT packets, and no PES start codes. Therefore sync framing is now established, but the captured bytes are not a validated MPEG-TS until the dynamically derived AES context is recovered and packets are decrypted. See [capture analysis](USBPCAP-ANALYSIS-2026-11-29.md).

Still missing: endpoint-to-pipe mapping, PID programming, complete pipe command setup fields, startup ordering, teardown ordering, the two 16-byte configuration/property inputs to the dynamic AES derivation helper, and full TS validation after decryption.

## Stream framing and conditional transform

The type-0x11 AES context derivation is now statically traced across the Presto! PVR application and KWorld driver. The driver mixes the AES-128 round-10 keys of the selected AP key, PC key, and captured device-information block `00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`, adding corresponding bytes modulo 256. The captured capability response `00 11` selects mode-0 AES processing. The HPVR routine that generates the 16-byte PC key is also recovered, but it uses Windows-specific inputs (system-volume serial, processor fields and Windows ProductId). The formula is known; the corresponding values are not present in USBPcap, and an equivalent Linux-side source has not been established. The effective `[Test] DisableEncryption` value from `NsDEV.ini` is also absent from the supplied application bundle. Do not substitute Linux machine identifiers or choose an AP-key branch without evidence. See [the Presto! PVR application analysis](PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md).



The type-0x11 AES context depends on a 32-byte Kernel Streaming property-ID-9 input. Its first block is validated against embedded 64-entry candidate tables using per-start challenge state; its second block is passed to the derivation helper with device-state fields. The USBPcap file cannot supply this upper-layer buffer. See [the property-ID-9 analysis](KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md).


The x64 BDA driver scans bulk data for eight sync markers separated by 188 bytes, accepting either `0x47` or `0xC7`. If the first three are `0xC7`, one branch clears bit 7 at each packet start.

For device type `0x11`, the `bRequest=0x02` capability probe controls the transform:

- Probe success sets `+0x4736A=1`; the packet routine copies 188-byte packets unchanged.
- Probe failure leaves the flag zero; the driver can normalize `0xC7` sync markers and apply the AES-128 path.
- The active AES key is dynamically derived, not the first 16 bytes of the static constant at VA `0x289C0`. The driver takes two 16-byte blocks from a 32-byte Kernel Streaming property-ID-9 input, combines them with device-state bytes and fixed `EF 00 EE FB` via helper VA `0x18AD0`, and builds contexts at `+0x46ED4` and `+0x47104`. The USBPcap capture cannot contain this upper-layer property buffer. The packet routine preserves bytes 0–6 and processes twelve 16-byte blocks at 15-byte strides, with one-byte overlap between blocks.

The read-only capture inspector is `scripts/inspect_ub320i_capture.py`; it extracts the endpoint `0x81` payload, identifies the single 16-byte discontinuity, and writes raw and sync-normalized diagnostic files. It does not decrypt packets. The packet AES context is dynamically derived from two 16-byte configuration/property inputs that are not carried as direct payloads in the capture, plus device-state bytes; the static data constant is not the active packet key. See [Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

## Evidence required

A first Windows USBPcap recording has been re-analyzed against the vendor driver. It confirms the alternate `0xC7` sync format, the failed `bRequest=0x02` capability check and selection of the AES packet path. The 16-byte stream discontinuity is identified. The captured `bRequest=0x13` initialization sequence exactly matches the driver's dynamic runtime-array loop. The Presto! analysis identifies the two halves supplied through Kernel Streaming property ID 9 and recovers the PC-key-generation algorithm, but the capture does not contain the upper-layer property buffer or the Windows-specific local values used to create it. AP-key branch selection also depends on the absent `NsDEV.ini` setting. Therefore the exact per-installation stream context has not yet been reproduced or validated. See [the 2026-11-29 analysis](USBPCAP-ANALYSIS-2026-11-29.md) and [the Presto! analysis](PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md).

For each control transfer, record:

- USB device address and interface;
- URB operation and transfer direction;
- `bmRequestType`, `bRequest`, `wValue`, `wIndex`, `wLength`;
- OUT payload or IN response;
- timestamp and relationship to the user-visible action.

For bulk transfers, record endpoint, direction, requested/actual length and payload availability. Preserve the complete original capture before applying filters.

## Implementation rule

Only implement an operation after its direction, setup fields, payload, response handling and position in the state machine are supported by evidence. Mock tests should cover the exact serialized transfer before physical-device testing. Never use blind vendor writes as a discovery method.


## Linux type-0x11 stream-mode selection helper

`kernel/ub320i_stream_mode.h` now models the Windows packet-path branch as a
pure, host-testable decision:

- Device type other than `0x11` is rejected as unsupported.
- A successful capability probe selects byte-for-byte packet copying after
  the preceding sync-normalization stage.
- A failed capability probe selects that same sync normalization followed by
  the type-0x11 AES transform.
- A nonzero separate stream-mode flag is rejected because its alternate
  packet routine is not reconstructed.

For the supplied capture, the capability probe returned `00 11` on every
attempt, so the vendor driver selected the AES branch. This helper does not
perform the probe and is not yet wired into the dormant crypto pipeline or
runtime. In particular, it does not resolve the missing KS property-ID-9
inputs needed to reproduce the Windows packet AES context. It is a guard
against silently treating every type-0x11 session as AES-capable, not proof
of decryption or Linux reception.


The helper is now consumed by the dormant record pipeline. The pipeline keeps
the two Windows type-0x11 branches explicit: it always applies the captured
188-byte sync normalization, then either forwards the normalized record
without AES or invokes the type-0x11 AES transform. AES mode requires an
initialized session; copy mode does not create or retain one. The new
`ub320i_stream_runtime_init_default_from_device_mode()` performs the
read-only capability probe, rejects an unknown nonzero alternate stream-mode
byte, and initializes the matching software pipeline. It sends no
state-changing request and submits no URB. Existing deterministic/random
initializers remain explicitly AES-mode APIs.


## Independent ASV5211 packet-sync cross-check

A separate Linux userspace implementation for the PLEX PX3 family documents
the same ASV5211 `0xC7` packet marker and clears bit 7 at each 188-byte packet
boundary before passing data to transport-stream readers:
[PX3 packet-sync implementation](https://github.com/Till0196/coax/blob/63643f0019187e6fef80f0e17294bc7535207b6c/internal/coaxd/usb/board/px3/packetsync.go).
This independently supports the sync-normalization stage used here.

That project also uses a different board-level guarded card-interface protocol
(requests `0x1A`/`0x1C`) for its PLEX tuner path. Those operations do not appear
in the UB320-i capture and are deliberately not imported into this driver.
Only the ASV5211 packet-sync behavior is treated as cross-model corroboration.
