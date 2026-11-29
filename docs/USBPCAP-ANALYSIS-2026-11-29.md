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

A vendor request `bRequest=0x0C` also returns 58 bytes containing the ASCII identity text `KWorld ISDB-T UB320-i`.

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

The x64 and x86 vendor BDA binaries both contain a `bRequest=0x14` builder that sets `wIndex=0x0000`. This capture instead consistently shows `wIndex=0x0001` for its 22 observed calls, alongside `wValue=0x02EE` and `wLength=2`. The capture therefore does not match that static builder as currently understood. Do not implement either index value until the exact source path/version is identified.

### The bRequest=0x13 sequence

At 17:54:10.498–17:54:10.809 JST, `bRequest=0x13` carries the following `wValue` sequence, with `wIndex=0`, `wLength=1`, and response `01` each time:

`8600, B110, 9008, 8018, 2C04, 5D14, 7D0C, 401C, 7A02, 5412, E20A, 921A, 7A06, 3116, 3B0E, 391E`

The final value `391E` is repeated four more times. Later `0x13` calls use `wValue=0xFFFF` during the active stream and `wValue=0x00FF` during teardown. The x64 vendor driver contains a type-`0x11` initialization loop whose low-byte sequence is the same bit-reversed order (`00,10,08,18,...,1E`), but its high bytes from the static driver constant are `B7,DE,68,9A,07,47,62,5E,39,D6,7E,45,10,9D,1A,C4`, followed by four `C41E` calls. These do not match the capture's high bytes or repeated `391E`. This is likely a different code path, build or runtime state; do not equate the captured sequence with the static loop or the 56-entry tuner table.

Requests `0x02` and `0x03` occur frequently with two-byte responses. Their setup fields and returned bytes are now available for correlation, but the trace alone does not assign each individual operation to a tuner I²C read, tuner I²C write, demodulator access or status poll.

## Bulk data and stream validation

The operational BDA driver also contains a `bRequest=0x02` capability probe that controls its stream transform. It uses `wValue=0x0900` for device index zero or `0x095A` for a nonzero device index, `wIndex=0`, and `wLength=2` (status byte plus one data byte), retrying up to ten times. The capture has 230 `0x02` requests; the exact probe request and response have not yet been isolated. Its success/bypass result is needed to select the correct offline stream-processing path.

The warm device receives bulk IN reads on endpoint `0x81` only.

- Read sequence begins at 17:54:11.139 JST, immediately after `bRequest=0x06`.
- First non-empty bulk completion: 17:54:14.191 JST.
- Last non-empty bulk completion: 17:55:30.639 JST.
- Payload captured: 865 × 4096 bytes plus one 2048-byte partial completion, 3,545,088 bytes total.
- No transfers on endpoint `0x82` were observed.

Eight bulk completions carry `USBD_STATUS_CANCELED`; most are zero-length cancellations around stream startup/teardown, and one is a 2048-byte partial completion during the stream. This status is consistent with a pipe being aborted/cancelled by the client; it is not by itself evidence of a device fault.

**The captured endpoint data is not yet validated as raw MPEG transport stream.** The earlier byte-level check found no consistent ordinary `0x47` sync byte at a 188-byte stride (nor at the common 192/204-byte candidate strides), but it did not test the alternate `0xC7` marker. Static analysis of the vendor BDA driver shows that it explicitly accepts either `0x47` or `0xC7` at eight packet starts spaced 188 bytes apart. For the type-`0x11` path, it may clear bit 7 on `0xC7` packet starts and conditionally apply an AES-128 transform. The transform key recovered from the driver is `151c1c0a5b616f1aad6046f2d50391c7`; the transform is bypassed if the `bRequest=0x02` capability probe succeeds. The exact probe result and whether the raw payload contains `0xC7` markers have not yet been checked in this capture. The user confirmed that the official KWorld application displayed actual live, moving TV video in its preview window during this capture session. This is an end-to-end success confirmation: the application received, processed and displayed live television while endpoint `0x81` reads were active. It does not establish whether the USB payload was already standard TS, C7-marked TS, or required the conditional transform. The capture must be rechecked before deciding what Linux should expose to DVB.

## Evidence summary and next work

Confirmed by this capture:

1. Four firmware control OUT transfers with the known request/offset/index/length layout complete successfully.
2. The warm device enumerates as `1B80:B320`.
3. The warm configuration has two bulk IN endpoints, `0x81` and `0x82`.
4. The application issues 464 vendor control requests, all with successful control completion.
5. A pipe start/stop-like `0x06` / `0x07` sequence brackets sustained reads from endpoint `0x81`.
6. 3,545,088 bytes of endpoint `0x81` payload were captured.
7. The user confirmed that the official KWorld application displayed actual live, moving TV video during this capture session. The capture is therefore a successful end-to-end reception/preview reference, even though the raw endpoint payload has not yet been identified as MPEG-TS.

Still unproven:

- Direct observation of cold VID:PID `1738:5211` in a device descriptor.
- Exact meaning and payload encoding for each `0x02` / `0x03` transaction.
- Exact reset-pin pulse timing and chip-ID validation logic.
- The three tuner I²C writes and complete 56-entry tuning table.
- Pipe/PID selection and why endpoint `0x82` is unused in this session.
- How the Windows driver/application transforms or frames endpoint `0x81` data before live video decoding; the raw payload did not show conventional MPEG-TS sync at tested strides.

The raw capture remains outside the repository. Preserve the user's original `.pcapng` as the source evidence; this document is a derived summary only.
