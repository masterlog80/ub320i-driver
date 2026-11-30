# Frontend status metrics reconstructed from the Windows driver

This note records the original x64 driver's lock-indicator and signal-level
paths. The Linux helpers are offline-only; they are not called by USB probe,
startup, streaming, or DVB registration.

## Lock indicator

The getter at VA `0x15284` calls VA `0x1AEDC`. For channel index zero,
the helper performs an I2C-shaped read from encoded address byte `0xEE`,
register `0x32`, and returns true exactly when:

```c
(value & 0x0a) == 0x0a
```

The read uses the existing retry helper (up to 10 attempts, 10 ms between
attempts). Nonzero channel indices return false without issuing a read.
The bit names and individual meanings are not known; the Linux helper keeps
the combined predicate without assigning semantics to either bit.

## Signal-level getter

The getter at VA `0x1520C` calls VA `0x1AF28`. It first requires the lock
indicator above. For channel zero it then reads, one byte at a time:

1. `0xEE:0x20`
2. `0xEE:0x21`
3. `0xEE:0x22`
4. `0xEE:0xD8`
5. `0xEE:0xD9`

Register `0x21` bit 2 selects one of two calibration tables. The raw
10-bit value is:

```c
raw = ((reg_d8 & 0x03) << 8) | reg_d9;
```

The lookup uses half-open intervals. A value below the first threshold maps
to 100; a value at or above the last threshold maps to zero; an in-range
value maps to the corresponding output entry.

### Mode 0

| Threshold interval | Output |
|---|---:|
| 0x32–0x36 | 0x58 |
| 0x37–0x3A | 0x52 |
| 0x3B–0x3D | 0x4C |
| 0x3E–0x46 | 0x46 |
| 0x47–0x50 | 0x40 |
| 0x51–0x54 | 0x3A |
| 0x55–0x5C | 0x34 |
| 0x5D–0x62 | 0x2E |
| 0x63–0x64 | 0x28 |
| 0x65–0x6E | 0x22 |
| 0x6F–0x73 | 0x1C |
| 0x74–0x7C | 0x16 |
| 0x7D–0x82 | 0x10 |
| 0x83–0x88 | 0x0A |
| 0x89–0x91 | 0x09 |
| 0x92–0x99 | 0x08 |
| 0x9A–0xA0 | 0x07 |
| 0xA1–0xA4 | 0x06 |
| 0xA5–0xAC | 0x05 |
| 0xAD–0xB0 | 0x04 |
| 0xB1–0xB9 | 0x03 |
| 0xBA–0xBC | 0x02 |

Below 0x32 maps to 100; 0xBD and above maps to zero.

### Mode 1

| Threshold interval | Output |
|---|---:|
| 0x21–0x23 | 0x58 |
| 0x24–0x25 | 0x52 |
| 0x26–0x27 | 0x4C |
| 0x28–0x29 | 0x46 |
| 0x2A–0x2B | 0x40 |
| 0x2C | 0x3A |
| 0x2D | 0x34 |
| 0x2E–0x2F | 0x2E |
| 0x30 | 0x28 |
| 0x31 | 0x22 |
| 0x32 | 0x1C |
| 0x33 | 0x16 |
| 0x34 | 0x10 |
| 0x35 | 0x0A |
| 0x36 | 0x08 |
| 0x37 | 0x07 |
| 0x38 | 0x06 |
| 0x39 | 0x05 |

Below 0x21 maps to 100; 0x3A and above maps to zero.

## Linux implementation boundary

`kernel/ub320i_frontend_status.h` provides:

- `ub320i_transport_frontend_lock_indicator()`
- `ub320i_frontend_strength_from_raw()`
- `ub320i_transport_frontend_read_strength()`

The helpers return transport errors rather than silently converting them to
zero, and preserve the output strength on read failure. They do not yet map
the vendor predicate to all Linux `FE_HAS_*` flags, nor do they claim BER,
SNR, or uncorrected-block measurements. No frontend is registered yet.
