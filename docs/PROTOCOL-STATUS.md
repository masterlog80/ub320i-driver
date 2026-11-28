# UB320-i operational protocol status

This document separates observations from implementation. It is deliberately not a command specification: request direction, setup fields, payload encodings, response lengths and ordering are not filled in unless recorded from evidence.

## Observed command families

The following request numbers and roles were reported from direct UB320-i hardware investigation:

| Request | Observed role | Implementation status |
|---|---|---|
| `0x17` | Register read | Not implemented |
| `0x03`, `0x02` | I²C operations | Not implemented |
| `0x08` | I/O pin operations | Not implemented |
| `0x04`, `0x05` | Bridge-register operations | Not implemented |
| `0x06`, `0x07` | Pipe start / stop | Not implemented |

Other request IDs exist and are not fully catalogued. Do not probe unknown requests by writing arbitrary values.

## Tuner programming

- The tuner is programmed over I²C through the demodulator's gate.
- Each tune performs three tuner writes.
- The write values are selected from a 56-entry table in the reference driver.
- The actual table bytes, tuner I²C address, demodulator I²C address, gate sequence, and per-write transfer shape have not yet been added here.

No frequency-to-register mapping should be invented from the Japanese channel raster. Until the table and transaction details are recorded, the software must refuse to tune.

## Startup sequence

Required startup behavior includes:

1. Hardware reset pulse.
2. Required delays between startup operations.
3. Retry handling.
4. Chip-ID read and validation.

The exact GPIO/pin, polarity, pulse duration, delay values, retry conditions and count, chip-ID address/request and expected value are not currently recorded. The removed prototype's software register reset writes do not implement this sequence.

## Endpoints and transport stream

- The warm device has two bulk IN endpoints.
- Endpoint `0x82` is not a status endpoint.
- The bridge's pipes deliver data for a selected PID.
- Pipe start and stop requests are `0x06` and `0x07`.
- The endpoint-to-pipe mapping and exact control-transfer parameters are not included in the available notes.
- No valid TS capture has been recorded in this repository.

## Kernel integration

The previous C module depended on DVB-USB v2 and DVB frontend support. The project's Armbian target, kernel `5.4.125-legacy-sunxi64`, does not provide TV/DVB support. The unverified kernel prototype was removed rather than presented as buildable or loadable.

## Safety rule

Only implement a request once its direction, request type, value, index, transfer length, payload, response handling and place in the device state machine are known. Do not use arbitrary vendor writes as a discovery technique on the physical tuner.
