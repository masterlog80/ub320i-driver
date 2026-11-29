# UB320-i operational protocol status

This file records observed behavior without pretending that request numbers alone define complete USB operations.

## Device identity

| State | USB ID | Evidence |
|---|---|---|
| Cold / bootloader | `1738:5211` | Vendor INF/configuration |
| Warm / firmware-loaded | `1b80:b320` | Vendor INF/configuration |

The checked-in image is 0x4000 bytes. Its byte-for-byte identity with the UB320-i vendor image is not yet established. The first Windows USBPcap session (2026-11-29) captured all four firmware OUT transfers with successful completion; see [capture analysis](USBPCAP-ANALYSIS-2026-11-29.md). The cold device descriptor itself was not captured before those transfers.

## Operational command families

The following roles were reported from direct UB320-i hardware investigation:

| Request ID | Reported role | Missing details |
|---|---|---|
| `0x17` | Register read | bmRequestType, value/index encoding, length, response |
| `0x03`, `0x02` | I²C operations | Which is read/write, payload format, address placement, stop/repeated-start semantics |
| `0x08` | I/O pins | Value/mask encoding, pin polarity, readback |
| `0x04`, `0x05` | Bridge-register operations | Read/write direction, address/data packing and response |
| `0x06`, `0x07` | Pipe start/stop | Pipe number, PID configuration, endpoint mapping, ordering |

Other command IDs exist and are not fully catalogued. Do not send arbitrary values to unknown requests.

## Windows URB observation: keep two fields distinct

The earlier static Windows analysis described a path with Windows URB function `0x17` (`URB_FUNCTION_VENDOR_DEVICE`) and USB setup packet `bRequest=0x14`. Other reported fields were `wValue=(opcode << 8) | 0x00EE`, `wIndex=0`, and a two-byte response.

URB function and USB setup `bRequest` are different fields. Separately, the hardware command notes identify request `0x17` as register read. The Windows capture must be inspected at the setup-packet level to understand whether the paths are related, distinct, or previously conflated.

## Startup

Required behavior reported from hardware:

1. Hardware reset pulse.
2. Delays between startup operations.
3. Retry handling.
4. Chip-ID read and validation.

Not yet transcribed: reset control request or GPIO, pin/value/mask, polarity, pulse width, delay values, retry conditions/count, chip-ID request/register and expected response bytes.

The previous Python and C prototypes' writes labelled reset are not the hardware reset sequence: they used the unverified `0x90`/`0x91` register interface.

## Tuning

Reported sequence:

1. Open the demodulator's I²C gate.
2. Issue three tuner I²C writes.
3. Use values selected from a 56-entry table.
4. Complete the demodulator/tuner sequence and verify lock.

Missing: demodulator and tuner addresses, gate control bytes, all three payload definitions, complete 56-entry table, frequency index mapping, delay/retry handling and lock register interpretation.

No frequency register write should be used as a substitute.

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
