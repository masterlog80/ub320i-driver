# UB320-i operational protocol status

This file records observed behavior without pretending that request numbers alone define complete USB operations.

## Device identity

| State | USB ID | Evidence |
|---|---|---|
| Cold / bootloader | `1738:5211` | Vendor INF/configuration |
| Warm / firmware-loaded | `1b80:b320` | Vendor INF/configuration |

The checked-in image is 0x4000 bytes. Its byte-for-byte identity with the UB320-i vendor image is not yet established.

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

Missing: endpoint-to-pipe mapping, PID programming, all pipe command setup fields, transfer sizes, startup ordering, teardown ordering, and verified TS packet format. A valid MPEG-TS capture is still required.

## Evidence required

A Windows USBPcap recording should include cold enumeration, firmware upload, warm enumeration, application initialization, tune to a known-good channel, sustained preview, preview stop and application close.

For each control transfer, record:

- USB device address and interface;
- URB operation and transfer direction;
- `bmRequestType`, `bRequest`, `wValue`, `wIndex`, `wLength`;
- OUT payload or IN response;
- timestamp and relationship to the user-visible action.

For bulk transfers, record endpoint, direction, requested/actual length and payload availability. Preserve the complete original capture before applying filters.

## Implementation rule

Only implement an operation after its direction, setup fields, payload, response handling and position in the state machine are supported by evidence. Mock tests should cover the exact serialized transfer before physical-device testing. Never use blind vendor writes as a discovery method.
