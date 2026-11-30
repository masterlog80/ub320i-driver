# USBPcap analysis — 2026-11-29

## Source and scope

This report summarizes the user-supplied `ub320i-full-session.pcapng`. The original capture is not stored in this repository because it includes traffic from other devices on the captured USB root hub.

- Capture interface: `USBPcap1`
- Capture host metadata: 64-bit Windows 11 23H2, build 22631
- File size: 7,183,336 bytes
- Captured packets: 56,753
- Capture interval: 2026-11-29 08:53:26.583–08:55:44.167 UTC (17:53:26.583–17:55:44.167 JST)
- One USBPcap root-hub interface was recorded. Unrelated USB devices also appear in the capture.

The report distinguishes directly captured fields from interpretations. No vendor command is assigned a meaning solely from its request number.

## Firmware loading and re-enumeration

The device at USB address 7 receives four vendor-device control OUT transfers. All four completed with `USBD_STATUS_SUCCESS`.

| Segment | Time (JST) | bmRequestType | bRequest | wValue | wIndex | wLength |
|---:|---|---:|---:|---:|---:|---:|
| 1 | 17:53:30.112 | `0x40` | `0xAB` | `0x0000` | `0x55DC` | `0x0C00` (3072) |
| 2 | 17:53:30.139 | `0x40` | `0xAB` | `0x2000` | `0x55DC` | `0x0400` (1024) |
| 3 | 17:53:30.148 | `0x40` | `0xAB` | `0x2800` | `0x55DC` | `0x1000` (4096) |
| 4 | 17:53:30.184 | `0x40` | `0xAC` | `0x3800` | `0x55DC` | `0x0800` (2048) |

The four OUT data payloads add up to 10,240 bytes. The offsets and lengths match the transfer plan previously derived from the vendor loader. The gaps between address ranges are real: these are not four contiguous chunks.

The device then appears at USB address 8. Its captured device descriptor identifies VID:PID `1B80:B320`. The warm descriptor was read at 17:53:31.905 JST, approximately 1.72 seconds after the final firmware transfer.

**Cold-ID limitation:** the capture does not contain a readable device descriptor for address 7 before firmware loading. Address 7 is identified as the bootloader-side device by its position in the sequence and the four firmware transfers, but this trace alone does not independently confirm its `1738:5211` VID:PID. That cold ID remains supported by the vendor INF/configuration evidence.

## Warm-device descriptors

The warm device descriptor returns:

- USB VID:PID: `1B80:B320`
- USB version: 2.00
- EP0 maximum packet size: 64 bytes
- One configuration

The 32-byte configuration descriptor describes one vendor-specific interface (interface 0, alternate setting 0, class/subclass/protocol `FF/FF/FF`) with two bulk IN endpoints:

| Endpoint | Transfer type | Max packet size | Observed in this capture |
|---|---|---:|---|
| `0x81` | Bulk IN | 512 bytes | Yes — sustained reads |
| `0x82` | Bulk IN | 512 bytes | No |

Endpoint `0x82` is therefore confirmed by the warm configuration descriptor as bulk IN, but this application session did not issue transfers on it. The capture gives no basis for calling it a status endpoint.

A vendor request `bRequest=0x0C` also returns 58 bytes. The response is a
status byte followed by a 57-byte EEPROM payload: `AE 36` magic, VID/PID
`1B80:B320`, identity strings, padding and a final flag byte. This layout
matches the EEPROM structure documented by the separate Linux ASV5211
MonsterTV driver; that cross-model source corroborates the EEPROM read only,
not UB320-i board GPIO/tuner behavior. Its exact setup packet is
`C0 0C 00 00 00 00 3A 00` (vendor IN, value/index zero, length 58), and its
successful completion begins:

```
01 AE 36 1B 80 B3 20 4B 57 6F 72 6C 64 20 20 20
20 49 53 44 42 2D 54 20 55 42 33 32 30 2D 69 20
20 55 42 33 32 30 2D 69 20 49 52 20 20 20 20 20
00 00 00 00 00 00 00 00 00 06
```

The Windows driver copies this 58-byte response at device-extension offset
`+0x5E0`. Consequently, the crypto inputs at `+0x5E3`, `+0x5E5`, and
`+0x611` are response offsets 3–4 (`1B 80`), 5–6 (`B3 20`), and 49–56
(eight zero bytes). With the fixed suffix `EF 00 EE FB`, the captured
16-byte device-information AES input is
`00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`.

## Driver binary associated with the capture

The user checked the Windows installation after the capture. The service `KWORLDUSBDTV_DM011` points to `C:\\Windows\\system32\\Drivers\\KWORLD_UB320i.sys`, and the file reports version `1.07.06.14`, length 107,136 bytes. Its SHA-256 is `c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8`, an exact match for the x64 `KWORLD_UB320i.sys` inside the supplied vendor ZIP (which has package/INF version `1.09.10.26`). The installed file is therefore byte-for-byte identical to the analyzed vendor binary. Its state was `Stopped` and start mode `Manual` at the time of the later query; that does not establish the state at capture time.

The `bRequest=0x14` setup fields are now reconciled with the same binary. The mode-4 builder at VA `0x15E78` initializes `wIndex` to zero, then copies the caller buffer starting at the low byte of `wIndex`. In the captured caller path, VA `0x1A8E8` writes literal `0x01` to a one-byte local buffer and calls retry wrapper VA `0x1A5B8` with `DL=0xEE`, `R8B=2`, copy length one and mode 4. The builder consequently emits `bRequest=0x14`, `wValue=0x02EE`, `wIndex=0x0001`, `wLength=2`. The x86 builder at VA `0x11574` has the same copy layout. This is not an alternate USB source or a different installed driver; the earlier note missed the post-initialization copy into `wIndex`.

## USB setup-packet observations

For the warm device, 464 vendor-device control setup packets were captured. All use `bmRequestType=0xC0` (device-to-host, vendor, device recipient); all corresponding control completions have status zero. The Windows USBPcap URB function field is `0x0017` for these vendor control requests.

The following table counts actual USB setup-packet `bRequest` values, not Windows URB function values:

| USB setup `bRequest` | Count |
|---:|---:|
| `0x02` | 230 |
| `0x03` | 107 |
| `0x04` | 8 |
| `0x05` | 22 |
| `0x06` | 1 |
| `0x07` | 3 |
| `0x08` | 20 |
| `0x09` | 9 |
| `0x0A` | 2 |
| `0x0C` | 1 |
| `0x12` | 2 |
| `0x13` | 32 |
| `0x14` | 22 |
| `0x17` | 3 |
| `0x1A` | 2 |

Useful examples from the trace:

- `bRequest=0x17`: `bmRequestType=0xC0`, `wValue=0x0002`, `wIndex=0x0000`, `wLength=3`; returned bytes are `01 11 52`. The x64 BDA driver's register-2 check treats `16 52` as type `0x16`; the `11 52` response selects its alternate type-`0x11` path. This is a USB setup request `bRequest=0x17`, distinct from the URB function field which also happens to be `0x0017`.
- `bRequest=0x14`: `bmRequestType=0xC0`, `wValue=0x02EE`, `wIndex=0x0001`, `wLength=2`; a representative response is `01 02`.
- `bRequest=0x06`: `bmRequestType=0xC0`, `wValue=0`, `wIndex=0`, `wLength=1`, response `01`, at 17:54:11.139 JST, immediately before the bulk-IN read sequence begins.
- `bRequest=0x07`: same value/index/length and response `01`, observed at 17:55:30.648, 17:55:31.117 and 17:55:31.134 JST, during teardown.

The `0x06` / `0x07` positions agree with the static vendor driver's one-byte pipe start/stop helpers, but pipe number, PID parameters and exact state-machine semantics are not established by these one-byte responses alone.

### Correction to the earlier static note for request 0x14

The supplied x64 vendor BDA binary's sole statically identified `bRequest=0x14` builder at VA `0x15E78` initially zeroes both bytes of `wIndex`, then calls the memory-copy routine at VA `0x20E60` with its destination at the low byte of `wIndex` (setup descriptor offset +3). The captured mode-4 caller chain explains the copied value: VA `0x1A8E8` writes `0x01` into a one-byte local buffer and passes it through retry wrapper VA `0x1A5B8` to builder mode 4. The builder sets `wValue=0x02EE`, copies that one byte into `wIndex` low, leaves `wIndex` high zero, and requests `wLength=2`. The common helper at VA `0x10FC0` copies this finished setup descriptor unchanged into a vendor-IN URB. The x86 builder at VA `0x11574` exhibits the same initialize-then-copy layout.

The independent PCAPNG parse confirms all 22 submissions have `bmRequestType=0xC0`, `wValue=0x02EE`, `wIndex=0x0001` and `wLength=2`, all to the same warm tuner device (bus 1, address 8). The requests cluster as 8, 8, 3 and 3 in time: 17:54:07.866–17:54:07.886, 17:54:10.123–17:54:10.142, 17:54:13.191–17:54:13.197, and 17:55:04.328–17:55:04.334 JST. The eight-operation helper at VA `0x1AD80` and the three selector calls (5/6/7) in the frequency routine at VA `0x1A78C` both route through the mode-4 caller branch; two executions of each are consistent with the observed group sizes. No kernel call stack was captured, so the burst correlation does not prove the reason for each invocation. The copied `0x01` byte is part of `wIndex`, not an OUT data-stage payload.

### Startup capability and secondary-helper retry chronology

The capture contains two top-level initialization runs, identified by fresh register-2 reads at 17:54:06.406 and 17:54:09.190 JST. Each run performs ten `bRequest=0x02`, `wValue=0x095A`, `wIndex=0`, `wLength=2` capability attempts. The first cluster runs at 17:54:06.778–07.021 and the second at 17:54:09.567–09.809. All twenty complete at the USB layer but return `00 11`; because the Windows helper expects leading status `01`, both capability checks fail at the protocol level.

The secondary-helper behavior is conditional and the retry bursts matter:

| Run / call | Submission interval (JST) | Result |
|---|---|---|
| First top-level run, helper call 1 | 17:54:07.028–07.277 | First `EE:01=01` write fails all ten attempts; the helper aborts immediately |
| First run, fallback GPIO | 17:54:07.298–07.617 | `0400`, `F000`, `0808`, 200 ms delay, then `0C00` and `F4F4` |
| First run, helper call 2 | 17:54:07.724–07.888 | `EE:01=01` fails four times and succeeds on attempt five; remaining 18 `EE` writes and all eight gated `C0` writes succeed |
| Second top-level run, helper call 1 | 17:54:09.841–10.144 | `EE:01=01` fails nine times and succeeds on attempt ten; remaining 18 `EE` writes and all eight gated `C0` writes succeed |

Therefore the full 19-write `EE` + eight-write `C0` block is completed twice, not three times. There are three helper invocations total: the first aborts after its first operation; the recovery invocation and the next top-level run each complete the block. The successful 19-write/8-write intervals are the later subranges documented in [the startup-helper reconstruction](STARTUP-HELPER-AND-POWER-CALLBACK-RECONSTRUCTION-2026-11-30.md).

### The bRequest=0x13 sequence

At 17:54:10.498–17:54:10.809 JST, `bRequest=0x13` carries the following `wValue` sequence, with `wIndex=0`, `wLength=1`, and response `01` each time:

`8600, B110, 9008, 8018, 2C04, 5D14, 7D0C, 401C, 7A02, 5412, E20A, 921A, 7A06, 3116, 3B0E, 391E`

The final value `391E` is repeated four more times. Later `0x13` calls use `wValue=0xFFFF` during the active stream and `wValue=0x00FF` during teardown. The x64 type-`0x11` initialization routine at VA `0x19185` reads the high bytes dynamically from a per-device array at object offset `+0x17EAF`; the low bytes follow the same bit-reversed sequence shown above. The 16 dynamic high bytes recovered from the capture are `86 B1 90 80 2C 5D 7D 40 7A 54 E2 92 7A 31 3B 39`. The routine's four final writes use the byte at object offset `+0x17EBE`, which is `0x39` in this session, producing four more `391E` values. **All 20 initialization calls therefore match the vendor routine exactly.** The earlier comparison against the static `B7 DE ... C4` constant was wrong: that is not the runtime array consumed by this loop. This `0x13` sequence is an initialization parameter array, not the 56-entry RF channel table.

Requests `0x02` and `0x03` occur frequently with two-byte responses. Their setup fields and returned bytes are now available for correlation, but the trace alone does not assign each individual operation to a tuner I²C read, tuner I²C write, demodulator access or status poll.

## Bulk data and stream validation

The operational BDA driver contains a `bRequest=0x02` capability probe that selects the type-`0x11` stream-processing family. For device index zero (the branch selected by this device), the vendor routine uses `wValue=0x095A`, `wIndex=0`, and `wLength=2`; it retries up to ten times with 10 ms delays. The capture contains **20** such requests, each returning `00 11`. The USB control transactions complete successfully, but the helper expects response byte zero to equal `01`, so this capability check fails and the alternate type-`0x11` path is selected. The device type is independently confirmed by its `bRequest=0x17` register-2 response `01 11 52`. The other 210 `0x02` calls in the capture are not all this probe.

A separate `bRequest=0x09` read controls whether the host applies the AES transform within that type-`0x11` path. Its setup packet is `C0 09 00 01 00 00 01 00` (`wValue=0x0100`, `wIndex=0`, one-byte IN response); this is distinct from the `0x09` zero-length command with `wValue=1`. The Windows helper at VA `0x1A648` retries up to ten times until the returned byte is exactly `01`. Its caller at VA `0x1678B` sets extension marker `+0x4736A` to `1` when the final result is nonzero, and to `0` only when it is zero. The packet routine at VA `0x19AE4` checks that marker: exactly `1` selects a 188-byte copy; other values select the twelve-block host AES transform. The capture contains **nine** completed `0x09/wValue=0x0100` reads, all returning `01`. Therefore this Windows session selected the **host-transform bypass/copy branch**. The successful `0x13` initialization writes do not prove that host-side AES was applied; they are separate device parameters.

The warm device receives bulk IN reads on endpoint `0x81` only. Its descriptor advertises a 512-byte maximum packet size.

- Read sequence begins at 17:54:11.139 JST, immediately after `bRequest=0x06`.
- First non-empty bulk completion: 17:54:14.191 JST.
- Last non-empty bulk completion: 17:55:30.639 JST.
- Payload captured: 865 × 4096 bytes plus one 2048-byte partial completion, 3,545,088 bytes total. This matches the vendor URB builder rounding its nominal `0x0FA0` (4000-byte) buffer length up to a 512-byte packet multiple (`0x1000`, 4096 bytes).
- No transfers on endpoint `0x82` were observed.

Eight bulk completions carry `USBD_STATUS_CANCELED`; most are zero-length cancellations around stream startup/teardown, and one is a 2048-byte partial completion during the stream. This status is consistent with a pipe being aborted/cancelled by the client; it is not by itself evidence of a device fault.

**The capture confirms the vendor's 188-byte `0xC7` framing, but it does not yet yield a validated MPEG-TS dump.** All 3,545,088 raw endpoint bytes have `0xC7` at successive 188-byte packet starts until one 16-byte discontinuity. The discontinuity begins at raw stream offset `2,369,928` and contains `11 1A 6C 34 CA D7 25 2F B6 AB 55 C3 97 B6 AA DE`; the next `0xC7` marker appears at offset `2,369,944`. It lies inside the 580th nonempty completion (zero-based index 579), a 4096-byte completion at local offset 392, timestamp 17:55:05.375323 JST. The preceding 2048-byte partial completion ends at cumulative stream offset 2,369,536; it is not itself where the 16-byte anomaly occurs.

For a diagnostic resynchronization only, omitting those 16 bytes yields 3,545,072 bytes: 18,856 complete 188-byte packets plus 144 trailing bytes. Every candidate packet begins with `0xC7`; normalizing that byte to `0x47` exposes plausible basic TS header fields (TEI=0, AFC counts: 1=17,762; 2=327; 3=767; no AFC=0). However, this is not yet a validatable transport stream: 85 packets have adaptation-field lengths outside the permitted packet bounds, PID 0/PAT is absent, and no PES start-code sequence is visible. The 85 structurally invalid records are dropped by the provisional TS parser. The absence of PAT/PES and the non-TS `0xC7` marker are not evidence of a failed AES transform here: the capture's `0x09` marker selects the copy branch, so the host AES transform is not run. The next unresolved task is to trace any downstream normalization/decapsulation between this copied vendor record and the BDA output pin.

When the host-AES branch is selected, the packet routine preserves bytes 0–6 and applies twelve 16-byte AES operations at 15-byte strides, with one-byte overlap between adjacent operations. In the captured session, marker `+0x4736A=1` selects a direct 188-byte copy instead. The static constant at VA `0x289C0` is **not** the active packet AES key. The context is built by helper VA `0x18AD0` from two 16-byte inputs supplied by the configuration/property path, device-state bytes at offsets `+0x611`, `+0x5E3`, and `+0x5E5`, and fixed bytes `EF 00 EE FB`; it stores a derived seed at `+0x17E9F` and constructs contexts at `+0x46ED4` and `+0x47104`. Those two primary 16-byte property inputs are supplied through the Windows Kernel Streaming property handler (property ID 9, 32-byte payload split into two 16-byte blocks); the USBPcap file records USB traffic, not this upper-layer property request. Consequently, this USBPcap does not validate the host AES transform or the post-copy record format. The property inputs and the exact downstream processing remain separate open questions. Static tracing identifies the property input interface, but the capture's selected copy branch means those inputs cannot be used to validate host AES output here.

The user confirmed that the official KWorld application displayed actual live, moving TV video during the session. The live-preview success is therefore established, while the exact decoded transport-stream bytes remain outstanding.

## Evidence summary and next work

Confirmed by this capture:

1. Four firmware control OUT transfers with the known request/offset/index/length layout complete successfully.
2. The warm device enumerates as `1B80:B320`.
3. The warm configuration has two bulk IN endpoints, `0x81` and `0x82`.
4. The application issues 464 vendor control requests, all with successful control completion.
5. A pipe start/stop-like `0x06` / `0x07` sequence brackets sustained reads from endpoint `0x81`.
6. 3,545,088 bytes of endpoint `0x81` payload were captured; the alternate `0xC7` sync marker is present at 188-byte cadence except for one 16-byte discontinuity.
7. The `bRequest=0x02` capability probe ran 20 times with `wValue=0x095A` and returned `00 11` each time, selecting the type-0x11 AES-processing branch.
8. The captured `bRequest=0x13` runtime initialization array exactly matches the vendor driver's dynamic-array loop, including four repeated `391E` writes.
9. The user confirmed that the official KWorld application displayed actual live, moving TV video during this capture session. The capture is therefore a successful end-to-end reception/preview reference, although the transformed packet payload is not yet validated as MPEG-TS.

Still unproven:

- Direct observation of cold VID:PID `1738:5211` in a device descriptor.
- Exact meaning and payload encoding for non-probe `0x02` / `0x03` transactions.
- Exact reset-pin pulse timing and chip-ID validation logic.
- The three tuner I²C writes and complete 56-entry tuning table.
- Pipe/PID selection and why endpoint `0x82` is unused in this session.
- The exact decoded endpoint `0x81` packet bytes after dynamic AES processing and complete TS validation.

The raw capture remains outside the repository. Preserve the user's original `.pcapng` as the source evidence; this document is a derived summary only.


The packet-AES input contract is now traced to Kernel Streaming property ID 9 (32 bytes, split into two 16-byte blocks); see [the property-ID-9 analysis](KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md). The user-mode property buffer is above the USB capture layer and is not contained in this PCAPNG.


### Type-0x11 dynamic parameter writes

The first 20 vendor-IN `0x13` setup packets in the capture have the following
`wValue` sequence (all use `wIndex=0`, `wLength=1`):

```
8600 B110 9008 8018 2C04 5D14 7D0C 401C
7A02 5412 E20A 921A 7A06 3116 3B0E 391E
391E 391E 391E 391E
```

Each synchronous completion returns one byte `01`. The first 16 high bytes
are bit-reversed mixed-seed bytes; the low bytes are the bit-reversed
`index * 8` sequence. The final word `391E` is sent four more times after
its initial sixteenth-parameter write. The Windows call site waits 30 ms
before the sequence and its shared request wrapper retries an individual
parameter up to 10 times with 10 ms between failures. No retries were needed
for these 20 captured writes. Subsequent `FFFF` and `00FF` values occur
later in the capture and are not treated as part of this key-parameter
sequence until their purpose is established.
