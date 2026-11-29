# UB320-i I²C write-without-STOP cross-check (2026-11-30)

## Conclusion

The captured KWorld `bRequest=0x14` operation is a **high-confidence match for the ASICEN I²C write-without-STOP transaction format** used by an independent ASV5211 implementation.

This is a protocol-encoding cross-check, not a direct measurement of the UB320-i's I²C waveforms or a blanket validation of every `0x14` call site. It does not authorize running the tuner startup or tuning sequence yet.

## Direct KWorld evidence

The supplied `KWORLD_UB320i.sys` x64 static analysis establishes:

- The common control helper at VA `0x10FC0` submits vendor-IN requests (`bmRequestType=0xC0`).
- Mode-4 builder VA `0x15E78` constructs `bRequest=0x14`.
- The builder initializes `wIndex` to zero and then copies caller bytes into the setup descriptor starting at the low byte of `wIndex`.
- Caller VA `0x1A8E8` writes a single byte `0x01` and calls retry wrapper VA `0x1A5B8` with selector `0xEE`, `R8B=2`, copy length one, and mode four.
- The resulting captured USB setup packet is `c0 14 ee 02 01 00 02 00`:
  - `bmRequestType=0xC0` (vendor IN)
  - `bRequest=0x14`
  - `wValue=0x02EE`
  - `wIndex=0x0001`
  - `wLength=2`

The installed operational SYS hash matches the analyzed vendor archive exactly. The same setup was captured 22 times in four timestamp clusters.

## Independent ASV5211 comparison

The public [`asicen-userland` implementation](https://github.com/Khronos31/asicen-userland/tree/ed215c847979634245fb6a189c582831c462cf44) targets different PLEX products that use an ASICEN bridge. It is not a UB320-i driver, so this is cross-model evidence only.

Its [`make_i2c_write_chunk()` implementation](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/src/write_protocol.cpp) documents and implements:
- request `0x03` for a regular I²C write;
- request `0x14` for the `no_stop` variant;
- vendor-IN direction for both;
- `wValue = slave | (register << 8)`;
- `wIndex` packed from the data bytes;
- `wLength = data length + 1`, including a leading status byte.

For the KWorld caller's inputs, the independent builder produces the exact captured descriptor:

| Field | KWorld capture | Independent no-stop builder |
|---|---:|---:|
| Direction / request | `C0 / 14` | `C0 / 14` |
| `wValue` | `02EE` | address `EE`, register `02` → `02EE` |
| `wIndex` | `0001` | one data byte `01` → `0001` |
| `wLength` | `2` | one data byte plus status → `2` |

This is a structural match across every setup field, not merely a shared request number. It makes the most likely interpretation of this specific KWorld call:

```text
I²C address byte = 0xEE
register          = 0x02
write data        = 0x01
STOP condition    = suppressed by the 0x14 operation
```

The address is preserved as the vendor driver's encoded address byte; this note does not silently convert it to a 7-bit address.

## Boundaries and unresolved points

- The KWorld static call chain and capture establish the exact USB setup packet and caller-provided fields.
- The external implementation strongly corroborates that the same ASV5211 request format means I²C write without STOP.
- The UB320-i's electrical I²C transaction and downstream device acknowledgement have not been observed independently.
- A subsequent direct disassembly and full-capture review established the companion standard-write request `0x03`, including its `wIndex` data packing; see [I²C read/write reconstruction](I2C-READ-WRITE-RECONSTRUCTION-2026-11-30.md).
- This does not yet map the tuner selector 5/6/7 calls onto `0x14`; their arguments and surrounding gate sequence need their own call-site correlation.
- A successful USB control completion is not, by itself, proof that the downstream tuner accepted a write.

## Linux implementation gate

A future driver helper can encode this exact vendor-IN no-STOP transaction shape, but it must remain unused until the surrounding KWorld call sequence, retry policy, response validation and tuner/demodulator gate state have been reconstructed.

Do not run the `0x14` transaction as a probe. Although the read/write request formats are now reconstructed, no GPIO, `0x13`, I²C, bridge, pipe or tuner operation should be enabled until the complete startup ordering and device-state preconditions have been established. No USB command was sent for this note.

## References

- [KWorld Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md), especially the `0x14` builder/caller chain and 22 matching capture submissions.
- [UB320-i protocol status](PROTOCOL-STATUS.md).
- Independent ASV5211 implementation (different PLEX hardware): [write-protocol builder](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/src/write_protocol.cpp), [protocol definitions](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/include/asicen/protocol.h).
