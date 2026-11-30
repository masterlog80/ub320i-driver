# UB320-i I²C read/write protocol reconstruction (2026-11-30)

## Summary

The KWorld operational driver and the supplied USBPcap capture establish a coherent three-operation I²C control family:

| Request | Best-supported role | Address/register encoding | Data encoding |
|---|---|---|---|
| `0x02` | I²C read | `wValue = address_byte | (register << 8)` | `wIndex` is caller supplied (zero in captured reads); IN data stage returns status byte plus read bytes |
| `0x03` | I²C write | `wValue = address_byte | (register << 8)` | 1–2 data bytes packed into `wIndex`; IN data stage returns status byte plus helper response |
| `0x14` | I²C write without STOP | Same basic setup-field format for the captured one-byte operation | Same `wIndex` data packing and status-prefixed IN response; independent ASV5211 implementation labels it no-STOP |

All three are vendor-IN control transfers (`bmRequestType=0xC0`). “IN” describes the USB control-transfer data stage, not the direction of the downstream I²C operation. For `0x03` and `0x14`, the I²C write byte(s) are carried in the setup packet's `wIndex`, not in a USB OUT data stage.

The `0x02` and `0x03` interpretations are supported by direct KWorld binary disassembly and captured setup/response packets. The no-STOP interpretation of `0x14` is separately cross-checked against the independent ASV5211 implementation in [I²C no-STOP cross-check](I2C-WRITE-NOSTOP-CROSSCHECK-2026-11-30.md).

## Direct KWorld disassembly

### Request `0x03`: write

The x64 helper at VA `0x11630` provides direct field-level evidence:

1. It rejects a caller data length greater than two bytes.
2. It allocates a receive buffer of `data_length + 1`.
3. It sets setup byte 0 to request `0x03`.
4. It places the caller's first setup argument in low `wValue` and the second in high `wValue`.
5. It initializes both `wIndex` bytes to zero.
6. It copies the caller data bytes to the setup descriptor starting at the low byte of `wIndex` (descriptor offset +3).
7. It sets `wLength = data_length + 1` and calls the common vendor-IN helper at VA `0x10FC0`.
8. On a completed transfer, it accepts the transaction only when response byte 0 is `0x01`; otherwise it returns failure. The helper does not copy the following response byte(s) to the caller.

This resolves the earlier mistaken reading that `wIndex` remained zero and that the local data buffer was merely preloaded receive data. The copy happens after the zero initialization and its destination is the setup packet's `wIndex` field.

### Request `0x02`: read

The x64 helper at VA `0x1153C`:

- sets request `0x02`;
- sets low/high `wValue` from the caller's address and register arguments;
- copies a caller-provided byte to the low `wIndex` byte (the observed captured reads use zero);
- sets `wLength = read_length + 1`;
- calls the same vendor-IN helper;
- requires response byte 0 to equal `0x01`, then copies the bytes after that status byte into the caller's buffer.

This matches the read semantics of the independent ASV5211 protocol implementation. The KWorld capability probe is a deliberate exceptional result: it asks for `wValue=0x095A`, `wIndex=0`, and two response bytes, but the device returns `00 11`. Since status is `00`, the KWorld helper treats the probe as unsuccessful. USB completion status remains zero; this is an application-level/device response status mismatch, not a USB transport error.

### Request `0x14`: no-STOP write

The previously documented mode-4 builder at VA `0x15E78` constructs the captured setup `c0 14 ee 02 01 00 02 00`. Its exact field match to the independent ASV5211 no-STOP write builder is covered in [I²C no-STOP cross-check](I2C-WRITE-NOSTOP-CROSSCHECK-2026-11-30.md).

## Capture correlation

The original `ub320i-full-session(1).pcapng` contains 416 paired control submissions/completions for the target warm device across the analyzed request set. The relevant request-specific results are:

### Request `0x02`

- 230 captured operations.
- 20 capability probes use `wValue=0x095A`, `wIndex=0`, `wLength=2`; every response is `00 11`.
- Reads from address byte `0xEE` include:
  - register `0x12` → `01 08` (26 reads);
  - register `0x20` → `01 1E` (25 reads);
  - register `0x21` → `01 92` (25 reads);
  - register `0x22` → `01 C0` (25 reads);
  - register `0x32` → `01 0A` (51 of 59 reads) and `01 02` (8 reads);
  - register `0xD8` → `01 00` (25 reads);
  - register `0xD9` → varying data values, each preceded by `01` (25 reads).

### Request `0x03`

- 107 captured operations.
- Example `c0 03 ee 01 01 00 02 00`: address byte `EE`, register `01`, one data byte `01`, response `00 01` on 23 captures and `01 01` on 2 captures.
- Example `c0 03 ee 02 00 00 02 00`: address byte `EE`, register `02`, data byte `00`, response `01 02` on 22 captures.
- Writes to address byte `EE` include registers `05`, `06`, `08`, `09`, `15`, `4D`, `A1`, `A5`, `AC`–`AF`, `B9`, `BD`, `C0`, `C4`, and `C5`.
- Writes to address byte `C0` include a register sequence for `00`–`07`, with captured data bytes including `10 F1 D8 9D 09 70 67 A0` in one cluster. Later tuning-related clusters show changed values for registers `06` and `07` (`73/70`, then `76/10`).
- The helper rejects any response whose first byte is not `01`. The repeated `00 01` replies above therefore represent unsuccessful device-level operations from the driver's perspective even though the USB URB itself completed successfully. The capture alone does not establish why those attempts returned status zero.

The low-byte address values are preserved exactly as encoded in the driver and USB setup packet. This note does not convert them to 7-bit I²C addresses or assert a physical bus address without direct bus-level evidence.

## Independent ASV5211 comparison

The independent [`asicen-userland` write-protocol builder](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/src/write_protocol.cpp) is for different PLEX products, but its setup-field encoding agrees:

- `I2cWrite` request `0x03`;
- `I2cWriteNoStop` request `0x14`;
- vendor-IN direction;
- low/high `wValue` = slave/address byte / register;
- `wIndex` = data packed low byte first;
- `wLength` = data length + status byte.

Its protocol also defines an I²C read operation using request `0x02`. This external implementation is corroborating evidence, not a source of UB320-i board-specific pin or bus assumptions.

## What this does not prove

- No physical I²C waveform or ACK bit has been captured at the tuner/demodulator pins.
- The exact 7-bit address conversion and which physical component sits at each vendor address byte are not established here.
- The meaning of all `0x03` register writes and all `0x02` reads is not yet identified.
- The initial failed `00 01` status responses are not explained.
- The `0xEE:0x02` gate-like open/close wrapper and its relationship to writes to encoded address byte `0xC0` are now correlated directly in the KWorld disassembly and 22 captured triplets; see [I²C gate and tuner-write reconstruction](I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md).
- Selector 5/6/7 are now mapped to the three-register channel-table programming sequence, including three exact capture-to-channel matches. The physical 7-bit address mapping and actual I²C electrical waveform remain unmeasured.

## Linux implementation gate

The request-field encodings can now be implemented as small helpers in a future research change, but do not call them from probe/startup yet. Before enabling any write on hardware, the complete KWorld startup order, prerequisite GPIO and gate state, caller retry policy, device-index behavior, response handling and register sequence need review as a single state machine.

No USB command was sent to prepare this note. No kernel driver behavior is changed by this documentation update.


## Linux implementation status

`ub320i_transport_i2c_read_retry()` now models the recovered per-operation retry policy for the currently observed one- and two-byte reads: request `0x02`, status byte `0x01`, up to 10 attempts with 10 ms gaps, and no output-buffer modification unless the full response succeeds. Host tests cover success after retries, exhaustion, short responses, request fields and length validation. The one-shot `ub320i_transport_i2c_read()` remains available for the startup capability probe's separate outer retry loop, preventing nested retries. These are transport primitives with no probe/startup or callback production caller.
