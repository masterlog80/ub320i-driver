# UB320-i I²C gate and tuner-write reconstruction (2026-11-30)

## Conclusion

The original KWorld x64 driver and the full USBPcap capture establish a repeatable three-transfer wrapper for device-index-zero tuner writes:

1. `0x14`: write `1` to encoded address byte `0xEE`, register `0x02`, without STOP;
2. `0x03`: write one byte to encoded address byte `0xC0`, at the caller-selected register;
3. `0x03`: write `0` to encoded address byte `0xEE`, register `0x02`.

This is strong evidence that `0xEE:0x02` is a gate/repeater-enable control surrounding access to the device at `0xC0`. The exact physical bridge identity and downstream electrical behavior remain unmeasured, so the role is described as gate-like rather than as a confirmed part number or pin function.

The same caller is used by the recovered frequency selector. Its tuner registers 5/6/7 are directly correlated with three values in the 56-entry Japanese ISDB-T channel table.

## Direct KWorld disassembly

### Retry wrapper at VA `0x1A5B8`

The routine passes its arguments to the mode builder at VA `0x15E78`. It treats return value `1` as success. For any other return it waits 10 ms and retries, up to ten attempts. This retry wrapper is called independently for each phase of the tuner-write wrapper.

### Tuner-write wrapper at VA `0x1A8E8`

The wrapper retains the device-index argument, the caller's one-byte register selector and the data pointer.

For device index zero, it first places literal byte `0x01` in a local buffer and calls the retry wrapper with:

- encoded address byte `0xEE`;
- register `0x02`;
- one data byte `0x01`;
- mode 4.

Mode 4 selects request `0x14`, the no-STOP write shape already reconstructed in [I²C no-STOP cross-check](I2C-WRITE-NOSTOP-CROSSCHECK-2026-11-30.md).

The wrapper then always calls the retry wrapper for the actual caller write:

- encoded address byte `0xC0`;
- register selector supplied by the caller;
- one data byte supplied by the caller;
- mode 0, selecting request `0x03`.

For device index zero, it finally calls the retry wrapper with:

- encoded address byte `0xEE`;
- register `0x02`;
- one data byte `0x00`;
- mode 0 / request `0x03`.

For nonzero device index, both `0xEE:0x02` operations are skipped; only the `0xC0` write is performed.

The KWorld request-field behavior is documented in [I²C read/write reconstruction](I2C-READ-WRITE-RECONSTRUCTION-2026-11-30.md): all these USB transfers are vendor-IN control requests, with the downstream I²C write byte carried in setup `wIndex`, not in a USB OUT data stage.

## Capture correlation

The supplied `ub320i-full-session(1).pcapng` was parsed offline and the submit/completion pairs were correlated by IRP pointer. The warm tuner is USB bus 1, device address 8.

There are exactly 22 complete open/write/close triplets. Every triplet has this shape:

| Phase | USB request | `wValue` | `wIndex` | `wLength` | Status-prefixed response |
|---|---:|---:|---:|---:|---|
| Open gate-like control | `0x14` | `0x02EE` | `0x0001` | 2 | `01 02` |
| Write tuner register | `0x03` | `0xC0 + (register << 8)` | data byte | 2 | `01 register` |
| Close gate-like control | `0x03` | `0x02EE` | `0x0000` | 2 | `01 02` |

All 22 USB completions have successful transport status and the device response starts with `0x01`. The open/write and write/close gaps are approximately 0.8–1.2 ms. This exact, repeated bracket corroborates the static caller logic.

### The 22 tuner writes

The capture consists of four clusters:

| JST time cluster | Writes | Register values at encoded address byte `0xC0` |
|---|---:|---|
| 17:54:07.866–17:54:07.888 | 8 | `00=10, 01=F1, 02=D8, 03=9D, 04=09, 05=70, 06=67, 07=A0` |
| 17:54:10.123–17:54:10.144 | 8 | Same `00..07` values repeated |
| 17:54:13.191–17:54:13.198 | 3 | `05=70, 06=73, 07=70` |
| 17:55:04.328–17:55:04.335 | 3 | `05=70, 06=76, 07=10` |

The first two clusters are identical eight-register initialization blocks. The last two clusters are separate three-register frequency selections.

## Eight-register tuner initialization

The routine at VA `0x1AD80` writes the following bytes to the same encoded
address `0xC0`, registers `0x00..0x07`, in order:

| Register | Value |
|---:|---:|
| `00` | `10` |
| `01` | `F1` |
| `02` | `D8` |
| `03` | `9D` |
| `04` | `09` |
| `05` | `70` |
| `06` | `67` |
| `07` | `A0` |

Each byte uses the same gate-open / target-write / gate-close wrapper as the
frequency selector. The USB capture contains two identical eight-write
clusters, each matching this table. The Linux helper
`ub320i_transport_tuner_initialize()` models one invocation; it does not
repeat the block automatically. In the recovered caller path, the 19-register
initialization group for encoded address `0xEE` runs first, followed by this
eight-register `0xC0` group. The Linux secondary-startup helper now reuses
this same implementation for its final eight writes. The identity and
semantics of the device behind `0xC0` remain unconfirmed.

## Correlation with the 56-entry channel table

The frequency routine at VA `0x1A78C` scans the 56-record table, accepts a requested frequency within ±1 MHz of a center frequency, and loads the two channel-specific bytes. It calls the wrapper at VA `0x1A8E8` for selectors 5, 6 and 7:

- selector 5 always receives `0x70`;
- selector 6 receives table byte A;
- selector 7 receives table byte B.

The captured values match three table entries exactly:

| Captured `C0:05/06/07` | Table channel | Center frequency |
|---|---:|---:|
| `70 / 67 / A0` | 13 | 473000 kHz |
| `70 / 73 / 70` | 22 | 527000 kHz |
| `70 / 76 / 10` | 24 | 539000 kHz |

The initialization blocks' register 5/6/7 values match channel 13. The two later selector triplets match channels 22 and 24. This is an exact static-table/capture correlation; the capture alone does not prove which UI event or user action selected each channel.

The frequency routine also uses a global serialization flag and a 30 ms delay after its three selector writes.

## Interpretation and limits

Established:

- The KWorld call graph brackets device-index-zero writes to encoded address byte `0xC0` with writes to `0xEE:0x02`.
- The open phase is request `0x14`, data `0x01`, mode 4 / no-STOP.
- The central tuner write and close phase use request `0x03`, mode 0.
- All 22 instances of the wrapper are visible in the supplied capture.
- Register selectors 5/6/7 and their payloads match the recovered channel table, including channel 13, 22 and 24 values.

Strongly suggested, but not electrically proven:

- `0xEE:0x02` enables an I²C gate/repeater for access to the tuner at encoded address byte `0xC0`, and clearing it disables that access path.

Still unresolved:

- The physical device identities behind encoded address bytes `0xEE` and `0xC0`; this note does not convert them to 7-bit addresses.
- The exact electrical bus START/STOP/ACK behavior at the demodulator and tuner pins.
- Whether the two identical eight-register blocks are a deliberate double initialization or an application retry/restart.
- How the status/lock checks and the remaining bridge/pipe/PID configuration relate to tuning and the encrypted bulk stream.

## Linux implementation gate

This documentation does not add any kernel code and does not authorize running the three-transfer sequence on the Linux test device. The current kernel module remains firmware loader plus read-only chip-ID probe.

Before enabling the wrapper in Linux, the remaining startup state helpers, GPIO sequencing, status handling, device-index rules, and stream configuration must be reviewed together. No USB command was sent while preparing this document.

## References

- [Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md), functions at VAs `0x1A5B8`, `0x1A8E8`, and `0x1A78C`.
- [I²C read/write reconstruction](I2C-READ-WRITE-RECONSTRUCTION-2026-11-30.md).
- [I²C no-STOP cross-check](I2C-WRITE-NOSTOP-CROSSCHECK-2026-11-30.md).
- [56-entry tuner channel table](TUNER-CHANNEL-TABLE-2026-11-29.md).
