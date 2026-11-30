# UB320-i bridge-register and stream-control reconstruction (2026-11-30)

## Scope

This note reconstructs the bridge-register request helpers and stream-resource lifecycle from the original KWorld x64 driver and the 2026-11-29 USBPcap session. It is offline analysis only. It does not add kernel code or authorize any new USB transaction.

The current Linux module remains limited to firmware upload and a read-only warm-chip identification request. It does not configure bridge registers, start/stop the stream path, tune, decrypt or register DVB.

## 1. Bridge-register access: requests 0x04 and 0x05

Both are vendor-IN control transfers through the common helper at VA `0x10FC0`. Here, USB IN describes the control data stage; writes to bridge registers are encoded in the setup packet.

### Request 0x04: read

The helper at VA `0x118B8` builds request `0x04`:

- `bmRequestType=0xC0`;
- `wValue` low byte = bridge register selector;
- `wValue` high byte = zero;
- `wIndex=0`;
- `wLength=read length+1`;
- returned bytes are copied after the first response/status byte.

The capture reads register `0x40` (`wValue=0x0040`, `wIndex=0`, `wLength=2`). It returns:

| JST observation | Response |
|---|---|
| 17:54:08.043 | `01 04` |
| 17:54:10.298 | `01 04` |
| 17:54:10.842–10.982 | `01 07` |
| 17:54:11.139–17:55:04.367 | `01 07` then `01 0F` |

The leading `0x01` is the helper's status byte. The second byte is the bridge register value. An independent ASV5211 implementation for PLEX hardware identifies register `0x40` as the channel-filter control register; its bit meanings are detailed below. The UB320-i capture matches those bit transitions exactly, although the external project uses different boards and tuner/demodulator wiring.

### Request 0x05: write

The helper at VA `0x11990` builds request `0x05`:

- `bmRequestType=0xC0`;
- `wValue` low byte = register selector;
- `wValue` high byte = first write-data byte;
- subsequent write bytes are copied low-byte-first into `wIndex`;
- `wLength=data length+1`;
- the device returns a status-prefixed response.

For the captured device index zero, the register selector is used directly. A nonzero device index causes bit 7 of the register selector to be set; that alternate encoding is not present in this capture.

The multi-register helper at VA `0x15BD8` divides larger writes into chunks of at most three bytes and advances the register selector by the actual size of the preceding chunk. It can optionally skip chunks whose bytes are all zero.

### Recovered PID-list write path (separate BDA property operation)

The top-level Windows property dispatcher begins at VA `0x15704` and reads
its internal selector from `[r13+0x10]` at VA `0x15784`. Two distinct cases
reach the PID paths:

- **Selector 1:** requires an even payload byte length. The dispatcher divides
  that length by two and calls the PID-list handler at VA `0x16C78` (call at
  `0x15894`) with the 16-bit PID count. The handler requires a non-null array,
  a nonzero per-device context state at object offset `+0x680`, and no more
  than 32 entries. It copies the supplied values to a 32-entry local table,
  zero-fills unused entries, then calls VA `0x15B50` to write all 32 slots.
- **Selector 2:** requires exactly eight payload bytes and calls the
  single-PID handler at VA `0x17758` (call at `0x15849`).

These selector values are internal dispatcher cases, not identified public
property IDs or GUID values. The Linux pure parser
`ub320i_pid_list_property_parse()` now decodes selector-1 payloads as
little-endian 16-bit values, preserves all 16 bits, and zero-fills the
remaining slots. It does not enforce the parent-context precondition at
`+0x680`, write the bridge table, or alter stream state.

The helper at VA `0x15B50` writes each entry as two bytes, high byte first,
at bridge register pairs `0x00/0x01`, `0x02/0x03`, …, `0x3E/0x3F`, through
request `0x05`. It stops at the first failed write; no retry is performed.
For channel zero the register selector is used directly; for channel one the
original helper sets bit 7 of the register selector. The Linux helper
`ub320i_transport_program_pid_filter_table()` reproduces this bounded
32-slot write operation through injected I/O and does not mask or reinterpret
the caller's 16-bit values.

A distinct single-PID property operation reaches VA `0x17758` with an
8-byte payload. That path masks its PID to 13 bits, snapshots 65 bytes
(registers `0x00..0x40`), stops the current channel/reader, issues a
filter-reset request, writes one PID to slot zero, updates register `0x40`,
and prepares the reader/channel again. Its byte-2 and dword payload fields
are not assigned meanings here. This single-PID reconfiguration path is
separate from the 32-entry PID-list operation and from the observed
`0x164DC` initialization/capture path.

The 65-byte snapshot also explains the full-table helper call at VA
`0x15BD8`: it can restore the saved PID/control-register image in chunks of
up to three bytes while skipping all-zero chunks. The Linux transport layer
now has a matching bounded request-`0x04` reader for registers `0x00..0x40`
and the chunked request-`0x05` writer. These primitives do not create a
universal Linux startup table; the image remains state captured from a
particular device/channel before reconfiguration.

These BDA property handlers have additional Windows object-state
preconditions. The Linux driver has no per-channel snapshot owner or
reconfiguration state machine, so the read/write primitives are deliberately
not called from probe, startup, PID-list programming, or the stream lifecycle
coordinator.

### Observed bridge-register writes

The capture contains:

| Request setup | Decoded operation | Response | Count |
|---|---|---|---:|
| `wValue=0x0740, wIndex=0, wLength=2` | register `0x40` = `0x07` | `01 07` | 4 |
| `wValue=0x0F40, wIndex=0, wLength=2` | register `0x40` = `0x0F` | `01 0F` | 4 |
| `wValue=0x1F41, wIndex=0x00FF, wLength=3` | register `0x41` = `1F FF` | `01 1F FF` | 7 |
| `wValue=0x1F43, wIndex=0x00FF, wLength=3` | register `0x43` = `1F FF` | `01 1F FF` | 7 |

The register `0x40` helper at VA `0x161D4` reads the current value, clears bits 0–1, optionally sets both bits, then writes the result. The companion helper at VA `0x15CEC` can set or clear bit 2; when it performs a read/modify/write, it also issues request `0x09` with the device-index and flag encoded in `wValue`.

A separate routine at VA `0x1643C` writes `1F FF` to registers `0x41` and `0x43`, retrying a failed helper call rather than proceeding after a failed write. The host regression suite checks the observed success-path ordering: request `0x09`, the register-`0x40` TS-input read/modify/write, writes of `1F FF` to `0x41` and `0x43`, then the opaque `0x0A` query. The helper `ub320i_transport_prepare_channel0_filter()` now composes this exact sequence through the injected I/O interface and aborts on the first failure. It has no production caller. The exact retry count/delay for the filter-word helper remains unknown and is deliberately not guessed. The setup fields and KWorld read/modify/write operations are directly established by disassembly. A separate ASV5211 implementation identifies `0x40` as the channel-filter control register and `0x41` and following registers as filter words after the PID table. Its PX-W3U3 V2 board code writes `0x1FFF` specifically to `0x41` and `0x43` before streaming when that board's rate-converter path is present. This corroborates that the UB320-i writes are channel-filter words, but does **not** establish the same rate-converter function on the UB320-i; keep the purpose of its `0x1FFF` values board-specific and unresolved.

## 1a. Cross-model ASV5211 channel-filter semantics

The public [Till0196/coax ASV5211 bridge implementation](https://github.com/Till0196/coax/tree/63643f0019187e6fef80f0e17294bc7535207b6c/internal/coaxd/usb/bridge/asv5211) is an independent implementation of the same ASICEN ASV5211 bridge. Its board backend is for PLEX PX-S3U/S3U2/W3U2/W3U3/W3U3 V2 products, not the KWorld UB320-i; those products have different tuners, demodulators and board wiring. The following are therefore shared-bridge/firmware corroborations, not permission to import PLEX-specific board settings.

The ASV5211 implementation defines a channel filter with `0x45` registers: a PID table below `0x40`, the control register at `0x40`, and filter words above it. It documents these control bits:

| Register `0x40` bit(s) | Independent ASV5211 description | UB320-i capture correlation |
|---|---|---|
| `0x03` (bits 0–1) | Enable/take the channel's TS input | `0x04 → 0x07` sets both bits |
| `0x04` (bit 2) | Reset mode value associated with request `0x09` | Request `0x09` uses `wValue=0x0100`; register is observed as `0x04` before the input bits are enabled |
| `0x08` (bit 3) | Channel filter run | The KWorld capture changes `0x07 → 0x0F` about 155 μs after request `0x06`; the independent PLEX implementation sets this bit before issuing its `0x06` command |

This is a close semantic match: the captured channel-zero filter-control values correspond to the independently documented TS-input, reset-mode and run bits. The activation order is not identical: KWorld sends `0x06` and then updates bit 3, whereas the inspected PLEX implementation sets bit 3 before its `0x06` command. Keep the KWorld order when eventually reconstructing the UB320-i path; do not copy the PLEX call order.

### Request `0x09`: channel-filter reset

The independent ASV5211 implementation uses request `0x09` with `wValue = channel | (mode << 8)` to reset one channel filter. For channel zero, mode one is exactly `wValue=0x0100`, as in all nine captured UB320-i request-`0x09` transactions. Its implementation sets bit 2 of the saved control-register value to the requested mode before issuing reset and then restores the saved filter state. The KWorld capture corroborates the request shape and mode value, but does not show the same full 0x45-register snapshot/restore sequence; do not assume identical preservation details.

### Requests `0x06` and `0x07`: per-channel stream start/stop

The independent ASV5211 implementation sends request `0x06` with `wValue=channel` after starting the host-side endpoint reader, and request `0x07` after stopping that reader. Its reader mapping is channel 0 → endpoint `0x81`, channel 1 → endpoint `0x82`. The KWorld capture has one start for `wValue=0`, three stop calls for `wValue=0`, and bulk-IN traffic on endpoint `0x81` only. This corroborates the interpretation as a firmware stream-channel lifecycle, not generic USB endpoint-halt requests.

### Filter words `0x41` and `0x43`

The independent implementation describes registers after `0x40` as channel-filter words and writes 16-bit values high-byte first. Its PLEX PX-W3U3 V2 path specifically writes `0x1FFF` to filter words `0x41` and `0x43` when the optional TS rate-converter path is present. The UB320-i capture uses the same register/value pair, so “channel-filter words” is supported; the PLEX-specific rate-converter purpose is **not** assigned to the UB320-i.

The external code and board documentation are pinned to commit `63643f0019187e6fef80f0e17294bc7535207b6c`: [bridge filter and stream helpers](https://github.com/Till0196/coax/blob/63643f0019187e6fef80f0e17294bc7535207b6c/internal/coaxd/usb/bridge/asv5211/asv5211.go), [PLEX stream startup](https://github.com/Till0196/coax/blob/63643f0019187e6fef80f0e17294bc7535207b6c/internal/coaxd/usb/board/px3/px3.go), [PLEX board scope](https://github.com/Till0196/coax/blob/63643f0019187e6fef80f0e17294bc7535207b6c/docs/boards/px3.md).
## 1b. Separate single-PID BDA property reconfiguration path

The Windows property dispatcher has a second operation (command selector 2,
8-byte input) that reaches VA `0x17758`. It is not part of the observed
`0x164DC` initialization routine. The payload fields and call order are
recorded in the [static driver analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md);
the short form is a 13-bit PID in bytes 0–1, an opaque byte 2, an unused byte 3,
and a 32-bit field in bytes 4–7 that is transformed to `ceil(value/5)`,
bounded to 1–40.

This property path:
1. Sends `0x07` and releases the existing reader.
2. Reads the 65-byte per-channel bridge image (`0x00..0x40`).
3. Issues `0x09`, with mode from a separate context byte.
4. Writes the new PID into slot zero.
5. Reads register `0x40` and, on read success, ORs bits 0 and 3 (`0x09`)
   into the existing value before writing it back.
6. Clears a 188-byte buffer and restarts the eight-slot reader/channel path
   through VA `0x16268` (reader allocation followed by request `0x06`).

The two per-channel extension records use a `0x11C` stride from extension `+0x3A8`; `ub320i_callback_channel.h` records the active/state/counter/snapshot/buffer offsets with host layout assertions.

The host-tested `ub320i_callback_handler.h` orchestrates the state-1 copy and state-2 counter/predicate decisions with the mock recovery executor. It is serialized by its caller and remains disconnected from production USB/URB callbacks.

The callback/state routine at VA `0x17960` uses per-channel state
`+0x3AC`, active marker `+0x3A8`, and counters `+0x3BC`/`+0x3C0`.
State 1 copies a bounded slice from extension `+0x40A`, then overlays caller-buffer offsets `+1..+4` from extension bytes `+0x40C`, `+0x40B`, `+0x40E`, `+0x40D` in that order; the count is returned through a separate length pointer. This exact layout is modeled in the host-tested decision result and a separate bounds-checked copy helper. The copy helper has no live callback caller. It then enters common
active-channel handling. State 2 compares the counters; when they differ it
updates the stored counter and invokes helper `0x1AEDC`. A true result returns
state 2 with no data; a false result changes state to 4 and enters common
active-channel handling. Other states also enter the common handling.

The common handling runs only when the per-channel active marker is 1. It
sends `0x07`, releases the old reader, issues `0x09`, restores the saved
65-byte image using `0x15BD8` (three-byte maximum chunks with zero-chunk
elision), then calls `0x16268` to allocate a new reader and issue `0x06`.
Successful restart clears the active markers; failures return an error.

Helper `0x1AEDC` returns false for a nonzero channel. For channel zero it
reads one byte using request `0x02`, encoded address `0xEE`, register
`0x32`; its wrapper retries up to 10 times with 10 ms delays between failed
attempts. It returns true only if the read succeeds and
`(value & 0x0A) == 0x0A`. The predicate's meaning is unknown and is not
evidence of tuner lock or reception. This callback/recovery path is separate
from the normal main initialization order and the single-PID property handler.

The pure branch-decision helper `ub320i_callback_recovery.h` models the state-1, state-2 counter/predicate, state-4, and active-marker decisions. It also calculates the bounded state-1 result length and evaluates the channel-zero helper's successful-read bit mask `0x0A` without assigning meanings to those bits. `ub320i_callback_executor.h` models the subsequent stop/release/reset/restore/reallocate/restart sequence using injected synchronous callbacks. Both are host-tested and have no USB or URB implementation or production caller. The executor uses conservative fail-stop handling for ambiguous error edges.

This path's ordering differs from the successful main initialization path:
the single-PID property handler sets TS-input and run bits together before
restarting the reader/channel; the main initialization path sets TS-input
first, then starts the reader and channel, then enables run bit 3. Keep the
paths separate. The pure parser `ub320i_single_pid_property_parse()` covers
only payload extraction and the bounded dword arithmetic; it does not run this
state machine or issue hardware commands.

## 2. Stream-resource lifecycle: requests 0x06 and 0x07

The helpers at VAs `0x112A4` and `0x11304` construct vendor-IN commands `0x06` and `0x07`, respectively. Both use a one-byte control data stage, `wIndex=0`, and place the stream-channel/device index in the low byte of `wValue`. The observed index-zero requests therefore have `wValue=0`, `wLength=1`, and response `01`. An independent ASV5211 implementation names these commands as per-channel stream start and stop, and associates channel 0 with bulk endpoint `0x81` and channel 1 with `0x82`. The UB320-i capture uses channel 0 and endpoint `0x81` only; it does not establish that a second physical tuner/channel is wired on this product.

### Request 0x06 is issued after stream resources are prepared

The helper at VA `0x16268` first invokes the stream-resource allocator at VA `0x123C4` with parameters for eight entries and a nominal `0xFA0`-byte transfer size. The bulk-URB builder at VA `0x120C0` rounds the submitted length up to a multiple of the endpoint maximum packet size. The captured endpoint `0x81` has a 512-byte maximum packet, so `0xFA0` (4000) rounds to `0x1000` (4096), matching the capture's 4096-byte completions. Only after successful allocation does the driver call request `0x06`; if the command fails, it invokes the matching cleanup helper at VA `0x125F0`. The Linux URB adapter now reproduces this descriptor-based rounding.

The supplied capture contains one request `0x06` at 17:54:11.139088 JST, after the bridge-register setup sequence. 155 microseconds later, the KWorld path reads register `0x40` as `0x07` and writes it to `0x0F`. The independent PLEX implementation performs the analogous filter-run update before its `0x06` command, so the activation order differs between products/drivers. This still strongly supports interpreting request `0x06` as the device-side start/enable action for the prepared acquisition path, but the exact KWorld order must be preserved.

### Request 0x07 precedes stream-resource cleanup

The command helper is called by the teardown routine at VA `0x17698` immediately before the resource cleanup helper at VA `0x125F0`. It is also called at the beginning of the reconfiguration routine at VA `0x17758`, before the old stream resources are released and rebuilt. A further call site at VA `0x17B1B` issues request `0x07` before cleanup in a queue/error handling path.

The capture contains three `0x07` submissions at 17:55:30.648, 17:55:31.117 and 17:55:31.134 JST, each returning `01`. Three request `0x13` operations with value `0x00FF` are interleaved in this shutdown/cleanup cluster.

This strongly supports interpreting request `0x07` as stop/disable for the stream-acquisition path. It does not prove that the USB device's endpoint is halted by this command or reveal whether it flushes a device-side FIFO, clears an internal pipe or merely gates a DMA engine.

### Bulk data observation

The same capture contains 3,545,088 bytes of bulk-IN data on endpoint `0x81`; endpoint `0x82` is unused. The control requests `0x06`/`0x07` are associated with software stream-resource lifecycle and the observed bulk path, but the exact mapping from bridge registers to endpoint framing, PID filtering and the encrypted stream is still unresolved.

## 3. Related controls that remain unnamed

- Request `0x09`: vendor-IN, `wValue=(mode << 8) | channel`, `wIndex=0`, one-byte response. The captured `0x0100` value means channel 0, reset mode 1 in the independent ASV5211 implementation. It is used to reset a channel filter; this matches the KWorld capture and register `0x40` bit-2 behavior. The exact full-filter save/restore behavior of the UB320-i remains unverified.
- Request `0x0A`: vendor-IN with zero setup values and one-byte response. The high-level caller stores the returned byte as state, but the protocol meaning is unknown.
- Request `0x12`: vendor-IN with zero setup values and one-byte response. The type-0x11 initialization path issues it after the `0x0A` query; its response is `01`. No more specific semantic name is justified yet.
- Request `0x13`: ASICEN initialization/control request used for the known initialization parameter sequence and other later values. The `0x00FF` calls occur with request `0x07` during shutdown; their role is not inferred here.

## 4. What can be implemented next

The field encodings for `0x04`/`0x05` and the call ordering around `0x06`/`0x07` are now sufficiently reconstructed for code review and helper design. However, **do not yet enable the bridge configuration or stream lifecycle in the Linux probe path**.

Before a first hardware operation, review the complete ordering across:
- chip identity and the GPIO sequence;
- ASICEN `0x13` initialization;
- I²C gate and tuner initialization;
- channel-filter reset (`0x09`), register `0x40` TS-input/run bits and filter-word writes to `0x41`/`0x43`;
- request `0x0A`/`0x12` checks;
- host stream-queue preparation, request `0x06`, endpoint `0x81` reading, and request `0x07` teardown.

No kernel code changes and no USB commands were made to prepare this document.

## References

- [KWorld Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md), especially helpers at `0x118B8`, `0x11990`, `0x15BD8`, `0x15CEC`, `0x161D4`, `0x1643C`, `0x16268`, `0x17698`, `0x17758`, and `0x17B1B`.
- [UB320-i protocol status](PROTOCOL-STATUS.md).
- [I²C gate and tuner-write reconstruction](I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md).
