# UB320-i operational protocol status

This file records observed behavior without pretending that request numbers alone define complete USB operations.

## Device identity

| State | USB ID | Evidence |
|---|---|---|
| Cold / bootloader | `1738:5211` | Vendor INF/configuration |
| Warm / firmware-loaded | `1b80:b320` | Vendor INF/configuration |

The checked-in image is 0x4000 bytes. Its SHA-256 now matches the image recovered from the original x86/x64 vendor `AS11Loader.sys` binaries exactly (`46d0b61554f436516445a8aafbc7114de434cc7d13a8bc964cb870d68c090967`). The first Windows USBPcap session (2026-11-29) captured all four firmware OUT transfers with successful completion; see [capture analysis](USBPCAP-ANALYSIS-2026-11-29.md). The cold device descriptor itself was not captured before those transfers.

## Operational command families

The following roles were reported from direct UB320-i hardware investigation:

| Request ID | Reported role | Missing details |
|---|---|---|
| `0x17` | Register-read helper | Vendor IN; `wValue` is an 8-bit register selector, `wIndex=0`, `wLength=1+data length`; helper drops the first response byte. One code path expects register-2 response `16 52`, while the capture note has `11 52`; reconcile before using as chip ID. |
| `0x03`, `0x02` | I²C-related operations | Vendor IN in the shared x64 helper; `0x02` returns status-prefixed data, `0x03` preloads a buffer but still uses IN direction. Exact bus transaction semantics and write payload encoding remain unresolved. |
| `0x08` | I/O pins | Vendor IN; two-byte `wValue` encoding and one-byte readback cached in device state. Pin polarity/mask semantics remain incomplete. |
| `0x04`, `0x05` | Bridge-register family | Vendor IN; `wValue` includes address/direction bits and response handling differs between the pair. Exact register semantics remain incomplete. |
| `0x06`, `0x07` | Pipe start/stop | Vendor IN, `wIndex=0`, one-byte response; captured zero-valued start and teardown requests fit the builders. Pipe/PID mapping remains unknown. |
| `0x13` | 16-bit parameter/register operation | Vendor IN; `wValue=(high byte << 8) | low byte`, `wIndex=0`, one-byte response. Captured values fit this packing; byte roles remain unproven. |
| `0x14` | Generic control operation | x64 static builder uses vendor IN, `wValue=(opcode << 8) | register`, `wIndex=0`, two-second timeout. Capture has `wIndex=1`, so the observed path is not yet reconciled. |

Other command IDs exist and are not fully catalogued. Do not send arbitrary values to unknown requests.

## Windows URB observation: keep two fields distinct

The original loader and the operational BDA driver both use Windows URB function `0x17` (`URB_FUNCTION_VENDOR_DEVICE`); this is not the USB setup packet's `bRequest`. The operational BDA driver's shared x64 helper sets `TransferFlags=1` (vendor IN). Its static `bRequest=0x14` builder uses `wValue=(opcode << 8) | register` and `wIndex=0`, but the captured `bRequest=0x14` packets have `wIndex=1`. This discrepancy is still open and must be resolved before implementing the request. See [the Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

## Startup

Required behavior reported from hardware:

1. Hardware reset pulse.
2. Delays between startup operations.
3. Retry handling.
4. Chip-ID read and validation.

One x64 code path reads register `2` using `bRequest=0x17` and expects bytes `16 52`; the capture note for a request with the same `wValue` reports `11 52`. Treat this as unresolved until the exact event/call path is matched. Not yet transcribed: reset control request or GPIO, pin/value/mask, polarity, pulse width, delay values, retry conditions/count and authoritative chip-ID response.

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

The 2026-11-29 session confirms the warm configuration has bulk IN endpoints `0x81` and `0x82`; only `0x81` was used. A `bRequest=0x06`, value/index zero, one-byte response (`01`) immediately precedes the sustained `0x81` read sequence; three similar `bRequest=0x07` calls occur during teardown. This agrees with the reported pipe start/stop roles, but does not yet reveal PID parameters or endpoint-to-pipe mapping. The captured 3.5 MB `0x81` payload does not show 188-byte MPEG-TS sync and is not yet a validated raw TS capture. However, the user confirmed that the official KWorld application displayed actual live, moving TV video during this capture session. This proves the captured Windows session achieved successful live reception and preview; investigation should now focus on the Windows data-path framing/processing between USB bulk reads and the video decoder, not assume tuner-lock failure. See [capture analysis](USBPCAP-ANALYSIS-2026-11-29.md).

Still missing: endpoint-to-pipe mapping, PID programming, complete pipe command setup fields, startup ordering, teardown ordering, and verified stream framing.

## Evidence required

A first Windows USBPcap recording has now been collected and analyzed. It includes firmware upload, warm enumeration, application control activity and sustained endpoint `0x81` reads. The user confirmed that live, moving TV video was displayed by the official KWorld application during this session. Treat this as the successful end-to-end reference capture. Follow-up work should reverse-engineer how the Windows driver/application handles the raw bulk payload, which does not show conventional MPEG-TS sync at the tested strides. See [the 2026-11-29 analysis](USBPCAP-ANALYSIS-2026-11-29.md).

For each control transfer, record:

- USB device address and interface;
- URB operation and transfer direction;
- `bmRequestType`, `bRequest`, `wValue`, `wIndex`, `wLength`;
- OUT payload or IN response;
- timestamp and relationship to the user-visible action.

For bulk transfers, record endpoint, direction, requested/actual length and payload availability. Preserve the complete original capture before applying filters.

## Implementation rule

Only implement an operation after its direction, setup fields, payload, response handling and position in the state machine are supported by evidence. Mock tests should cover the exact serialized transfer before physical-device testing. Never use blind vendor writes as a discovery method.
