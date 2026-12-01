# UB320-i type-0x11 bring-up audit and implementation boundary

Date: 2026-12-01

## Purpose

This document consolidates the KWorld x64 static call-path analysis, the
2026-11-29 USBPcap capture, and the current Linux helper implementation into
one staged bring-up map. It is an offline engineering audit. It does not
authorize or perform new USB writes.

The physical Linux validation currently stops at:

- cold bootloader `1738:5211` firmware upload;
- warm re-enumeration as `1b80:b320`;
- read-only chip identification (`status=01, id=1152`);
- read-only EEPROM identity validation;
- read-only capability diagnostic (ten complete `00 11` responses).

The asynchronous firmware path was physically tested after PR #141. The
supplied reconnect log had no `hub_event hogged CPU` warning. No tuner,
demodulator, bridge, filter, or stream operation was run on Linux hardware.

## Stage map

| Stage | Evidence and observed behavior | Linux implementation | Current status |
|---|---|---|---|
| Cold firmware loader | Direct USB capture and recovered loader image: cold ID `1738:5211`, four segments totaling 10,240 bytes, jump index `0x55DC`, warm ID `1b80:b320`. | `ub320i_fw.c`, verified image/segment table, dedicated unbound workqueue. | Physically validated. |
| Warm chip identification | Request `0x17`, register 2, response `01 11 52`; ASV5211 type `0x11`. | Read-only warm probe. | Physically validated. |
| Device configuration | Request `0x0C`, 58-byte status-prefixed EEPROM response; magic `AE 36`, VID/PID `1B80:B320`, and three fields feed device-information derivation. | Read-only diagnostic and config parser. | Physically validated for identity; derived session acceptance is not. |
| GPIO/capability startup | Direct KWorld call path at VA `0x164DC` and helper `0x162C8`; type-0x11 pulse sequence; capability request `0x02/0x095A` returns `00 11` in capture. | Mockable startup state machine; opt-in only. | Mock-tested; not run on Linux hardware. |
| Secondary helper / tuner initialization | VA `0x1A6C4`: 19 writes to encoded `0xEE`, then eight gate-wrapped writes to encoded `0xC0`. Two complete groups and one aborted attempt are present in capture. | `ub320i_transport_secondary_startup_helper()` and `ub320i_transport_tuner_initialize()`. | Mock-tested; no physical tuner writes. |
| Conditional request `0x12` | VA `0x16A9D`; issued for type `0x11` when capability flag is zero. Two captured one-byte responses are `01`; caller does not inspect them. | Opaque request builder/helper exists. | Not wired; meaning remains unknown. |
| Dynamic request `0x13` parameters | VA `0x19185`; 16 per-session values followed by four repetitions. Captured initialization values are documented below. | Crypto-session derivation and parameter transport helpers exist. | Offline KAT/mock only; no physical acceptance. |
| Channel-filter setup | Captured `0x09`, register `0x40` read/modify/write, `0x1FFF` writes to `0x41`/`0x43`, then opaque `0x0A` query. | Mockable bridge/filter helpers. | Offline only; no physical filter writes. |
| Stream reader/channel | Captured lifecycle allocates reader resources, starts channel with `0x06`, then sets register-`0x40` filter-run bit 3. Stop uses `0x07` before teardown. | URB, ordering, stream-lifecycle and DVB composition helpers. | Mock/offline only; not wired to probe or DVB. |
| Record transform / TS | Endpoint `0x81` contains 188-byte vendor records with `0xC7` sync and type-0x11 AES transform. | Framer, session, AES transform, sink and TS validators. | Synthetic KATs only; no decrypted hardware stream or valid TS. |

## Reconstructed type-0x11 GPIO and secondary-helper flow

The captured device is type `0x11`. For device index zero, the main startup
routine first issues GPIO mode-nonzero requests:

1. `0x08`, `wValue=0x0C00`; wait 80 ms.
2. `0x08`, `wValue=0xF4F4`; wait 100 ms.
3. Type-0x11 pulse: `0x10FF`, `0x1000`, `0x10FF`, with 50 ms after each.
   Captured raw replies are `F7`, `E7`, `F7`.
4. Capability request `0x02`, `wValue=0x095A`, ten attempts. The captured
   response is `00 11` each time. USB transfers complete, but status byte
   `00` fails the helper's required `01`, leaving capability false.

The capability-false result has downstream consequences: the type-0x11
request `0x12` call is not skipped, and the alternate AES packet branch is
selected. The capability response is not a USB transport failure.

The secondary helper at VA `0x1A6C4` first writes 19 registers to encoded
address byte `0xEE`. It sleeps 10 ms after its first and eighteenth writes.
It then writes eight registers to encoded address byte `0xC0`, each using
the captured wrapper:

- request `0x14`: `0xEE:0x02 = 1` (no-STOP gate-open phase);
- request `0x03`: one-byte target write to `0xC0`;
- request `0x03`: `0xEE:0x02 = 0` (gate-close phase).

The eight tuner initialization bytes are:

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

The capture contains three helper invocations across two top-level runs:

- First run, helper invocation 1: initial `EE:01=01` fails ten times and
  aborts. The fallback GPIO phase runs.
- First run, helper invocation 2: initial `EE:01=01` fails four times,
  succeeds on attempt five, and the remaining 18 `EE` writes plus eight
  `C0` writes complete.
- Second run, helper invocation 1: initial `EE:01=01` fails nine times,
  succeeds on attempt ten, and the remaining 18 `EE` writes plus eight
  `C0` writes complete.

Therefore the capture contains two complete 19-plus-8 programming groups,
not three. The Linux mock tests reproduce both the recovery and direct-success
cases. They do not establish the electrical role or pin mapping of the GPIOs,
the physical identity behind encoded address bytes `0xEE`/`0xC0`, or
whether successful writes produce tuner lock.

## Frequency selection

The vendor x86/x64 driver contains a byte-identical 56-entry channel table
for ISDB-T channels 13–68 (473–803 MHz, 6 MHz spacing). It accepts a request
within ±1 MHz of a table center and writes tuner selectors 5, 6 and 7:

- register 5 always receives `0x70`;
- registers 6 and 7 receive the selected table bytes;
- the three writes use the same gate-open/write/close wrapper;
- the vendor routine waits 30 ms, then applies the divider with an ungated
  `EE:01=02` write.

The capture correlates channel 22 (527 MHz) and channel 24 (539 MHz) selector
values with the table. The Linux helper reproduces the table and sequence,
including the final apply write, but remains uncalled by probe/startup. The
capture does not establish RF lock or reception.

## Dynamic session parameters

The type-0x11 parameter routine at VA `0x19185` sends 16 `0x13` requests.
The low bytes are the bit-reversed index sequence:

```
00 10 08 18 04 14 0C 1C 02 12 0A 1A 06 16 0E 1E
```

The high bytes are derived per device session; they are not a fixed
initialization constant. In the supplied capture they are:

```
86 B1 90 80 2C 5D 7D 40 7A 54 E2 92 7A 31 3B 39
```

Four additional requests repeat the final high byte with low byte `1E`,
producing four more `391E` values in that captured session. Later `0x13`
values `FFFF` and `00FF` belong to active-stream and teardown paths and
are not part of the initial 20-value block.

The Linux crypto-session code derives the host AES context and the dynamic
parameter bytes from one ephemeral session input plus the AP key and
EEPROM-derived device-information block. The session transport helper sends
the derived 16 values and four repeats, then wipes its temporary high-byte
array. The Linux random-session-input design is a static-analysis-based
proposal, not hardware-validated. Never hard-code the captured vector or
reuse Windows machine-specific identifiers.

## Filter and stream path

The capture and static analysis support the following partial order:

- Filter reset request `0x09` for channel zero/mode one.
- Read/modify/write bridge register `0x40` to enable TS input (bits 0–1).
- Write `1F FF` to filter words `0x41` and `0x43`.
- Issue opaque request `0x0A`; the initialization caller folds transfer
  status and the raw response byte into internal fields. In the capture it
  returns `01`; that byte is not a tuner-lock or generic ready indication.
- Allocate/start the host reader, issue `0x06` for channel zero, then set
  filter-run bit 3 in register `0x40`. The captured register transition
  `07 -> 0F` occurs about 155 μs after `0x06`.
- On shutdown, issue `0x07` before tearing down host stream resources.

The exact retry policy for the two `1FFF` filter-word writes and the
board-specific purpose of those words remain unresolved. PID-list programming
is a separate property-driven path and must not be conflated with the
initialization sequence. The 32-slot PID table is not written in the captured
startup path because the `0x0A` state fold selects the bypass branch.

## Current Linux wiring and hard safety boundary

The live module currently does the following:

- Cold identity: asynchronously loads and uploads the verified firmware.
- Warm identity: performs the read-only chip-ID request.
- Optional diagnostics: EEPROM identity and capability reads are separately
  opt-in and read-only.
- Optional `enable_startup=1`: executes only the reconstructed GPIO,
  capability and secondary-helper segment, then returns. It does not run the
  later filter, stream, session-parameter or DVB stages.

The pure/injected-I/O helpers for the later stages are compiled and tested
offline, but are not called from probe or startup. Keep `enable_startup`
disabled. Do not enable it as a shortcut to tuner lock. Do not add GPIO/I2C,
bridge/filter, `0x12`, `0x13`, channel-start or bulk-stream calls to the
live probe path until the full state machine, device lifetime, rollback and
physical acceptance criteria have been reviewed.

## Remaining blockers before a controlled hardware bring-up

1. Establish the precise call ordering and state dependencies across the
   GPIO/secondary helper, opaque `0x12`, dynamic `0x13`, filter setup and
   reader/channel start.
2. Decide and validate the Linux ephemeral session input strategy. The
   Windows PC-key is an input to key derivation, not a driver-validated
   machine credential; random replacement remains a hypothesis until the
   device accepts the derived parameters and the resulting stream validates.
3. Keep `0x0A` and `0x12` opaque. Do not use their response bytes as lock,
   reset, ready or power indicators.
4. Keep GPIO electrical meaning, tuner/demodulator identities and physical
   I2C bus behavior explicitly unresolved.
5. Define a staged, reversible hardware test with a stop point after each
   operation and a known recovery path before sending any writes.
6. Require evidence of lock through the recovered `EE:32` predicate, then
   valid decrypted 188-byte MPEG-TS packets, PAT/PMT, continuity counters
   and expected service PIDs before claiming reception.

## Sources

- `docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md`
- `docs/USBPCAP-ANALYSIS-2026-11-29.md`
- `docs/STARTUP-HELPER-AND-POWER-CALLBACK-RECONSTRUCTION-2026-11-30.md`
- `docs/GPIO-STARTUP-RECONSTRUCTION-2026-11-30.md`
- `docs/TUNER-CHANNEL-TABLE-2026-11-29.md`
- `docs/I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md`
- `docs/OPAQUE-STATUS-REQUESTS-0A-12-ANALYSIS-2026-11-30.md`
- `docs/PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md`
- `docs/BRIDGE-STREAM-CONTROL-RECONSTRUCTION-2026-11-30.md`
- `docs/FRONTEND-STATUS-RECONSTRUCTION-2026-11-30.md`
