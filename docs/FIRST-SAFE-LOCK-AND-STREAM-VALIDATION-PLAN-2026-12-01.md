# First safe lock and stream-validation plan

Date: 2026-12-01

## Status and safety boundary

This is an offline plan. It does not enable startup, register a DVB frontend,
issue USB writes, start bulk reads, or change the driver's hardware-facing
behavior. The only physically validated Linux path remains cold firmware
upload/re-enumeration followed by warm-device read-only identity and
capability diagnostics.

**Do not run the Linux tuner/stream path yet.** Two prerequisites remain
unresolved:

1. The Linux type-0x11 session currently substitutes a fresh CSPRNG PC key.
   The CPU KAT proves the host derivation is internally consistent; it does
   not prove that the physical UB320-i accepts the resulting request-0x13
   values.
2. The exact ordering of opaque request 0x12 relative to the request-0x13
   session block is not established. The capture timestamps 0x13 after the
   second successful secondary-helper block and before channel start 0x06,
   while static analysis places 0x12 in the type-0x11 initialization routine.
   No call stack ties the two operations together.

Keep `enable_startup=false`. Do not add a production caller for the dormant
frontend predicate, tuner helper, bridge/filter helpers, bulk reader, or DVB
adapter as part of this documentation task.

## What the evidence actually says

### Lock predicate

The Windows SignalPresent and SignalLocked property handlers both call the
same channel-zero helper. It reads encoded address `0xEE`, register
`0x32`, through the request-0x02 retry wrapper. The helper returns true only
when the read succeeds and:

```c
(value & 0x0a) == 0x0a
```

The read wrapper retries up to ten times, waiting 10 ms between failed
attempts. Nonzero channel indices return false without a read. The meaning of
the two masked bits is unknown; this document deliberately does not name
them.

This predicate is a vendor status indication used by the Windows BDA
SignalPresent/SignalLocked properties and a callback state/recovery branch.
Static evidence does **not** place it as a mandatory step in the main
`0x164DC` type-0x11 initialization routine. It is therefore incorrect to
describe it as a synchronous “tune completed” return from the tuner-write
routine.

### Frequency selection is a separate operation

The Windows frequency routine at VA `0x1A78C` selects a record from the
56-entry channel table, writes tuner registers 5, 6 and 7 through the
gate-wrapped tuner helper, waits 30 ms, then performs the final ungated
`0xEE:0x01=0x02` apply/commit write.

The supplied capture contains:
- channel 13 default/init values: `05=70, 06=67, 07=A0`;
- a selection of channel 22 (527 MHz): `05=70, 06=73, 07=70`;
- a selection of channel 24 (539 MHz): `05=70, 06=76, 07=10`.

These are observed Windows-driver writes and static table matches, not Linux
hardware tuning results. The frequency routine is separate from the main
type-0x11 USB initialization path.

### Initialization, session, filter and stream chronology

The captured main type-0x11 path shows this broad order:

1. Warm chip type detection and the GPIO/secondary-helper startup path.
2. Filter reset request `0x09`, register-`0x40` TS-input update, and filter
   words `0x41`/`0x43` programmed to `0x1FFF`.
3. Opaque request `0x0A` and its state fold.
4. Conditional opaque request `0x12` on the type-`0x11`, capability-false
   branch. Its response byte is ignored by the immediate caller.
5. Session-derived request-`0x13` initialization writes.
6. Channel start request `0x06`.
7. Bulk-IN endpoint `0x81` submissions immediately after channel start.
8. Register `0x40` changes from `0x07` to `0x0F` about 155 microseconds
   after `0x06`, setting the captured run-bit transition.

The chronology in this capture independently timestamps the 20 request-0x13
writes between 17:54:10.498 and 17:54:10.809 JST, channel start at
17:54:11.139 JST, and the register-`0x40` transition about 155 microseconds
later. The exact request-0x12 versus request-0x13 ordering remains unresolved:
do not convert the numbered list above into a proven 0x12-before-0x13 edge.
The capture's temporal evidence only proves the 0x13-before-0x06 and
0x06-before-run-bit edges.

A separate Windows single-PID reconfiguration property follows a different
order: it sets register-`0x40` bits 0 and 3 before preparing the reader and
issuing `0x06`. Do not mix that reconfiguration sequence with the main
initialization chronology.

### Where lock polling belongs

The Windows lock predicate is reached from:
- BDA SignalPresent / SignalLocked property requests; and
- a callback state-2 branch, after its producer/consumer counter check.

The callback branch can return the state-2 result without a predicate read
when the counters match. When they differ, it updates the consumer counter,
then evaluates the predicate. A false result moves the callback state to
state 4 and enters its recovery path.

Consequently, the evidence supports treating `EE:32` as a status observation
after the relevant device/channel state exists, not as an undocumented
initialization write or a substitute for the frequency apply step. It does
not establish the exact wall-clock delay between tuning and the first
property/callback poll.

## Reversible staged hardware plan

The stages below are deliberately gated. The first two describe behavior
already exercised or safe read-only observation. Stages 3–7 are a future
controlled experiment only after the two prerequisites above are resolved
and the user explicitly authorizes hardware testing. No stage is executed by
this plan.

### Stage 0 — Preserve a known baseline

- Record kernel version, module version, USB topology, and current device
  identity.
- Confirm the module parameter remains `enable_startup=false`.
- Keep the tuner disconnected from any production DVB/recording workload.
- Save the current dmesg and device enumeration output.

**Checkpoint:** stop if the device is not in the expected cold or warm state,
if another driver owns the interface, or if the baseline differs from the
known-good 1738:5211 -> 1b80:b320 transition.

**Rollback:** no hardware state has been changed; unload only the diagnostic
module if necessary and leave the device disconnected.

### Stage 1 — Cold firmware upload and warm identity

- Exercise only the already validated asynchronous firmware upload path.
- Confirm four segments / 10,240 uploaded bytes and warm re-enumeration.
- Confirm warm VID:PID `1b80:b320`, register-2 chip identity response
  `status=01, id=1152`, and read-only EEPROM identity validation.
- Record capability-probe result as a protocol diagnostic; `status=00`
  means unsupported at the protocol level, not a USB transport failure.

**Checkpoint:** any upload, re-enumeration, identity, or EEPROM mismatch is
a hard stop. Do not continue into startup or tuner programming.

**Rollback:** disconnect/reconnect the device; do not issue bridge, tuner,
GPIO, filter, or stream commands.

### Stage 2 — Read-only lock-predicate correlation on a known-good Windows path

This is the lowest-risk way to validate the *meaning and observed behavior*
of the status helper before relying on it in Linux.

- Use the existing, known-good Windows vendor driver and its normal BDA
  property interface; do not install or replace drivers as part of this
  experiment.
- With a known receivable channel/frequency, query SignalPresent and
  SignalLocked through the normal BDA interface. Record only the boolean
  result and whether the property query succeeded.
- Repeat once with no usable RF input (for example, antenna disconnected)
  if this can be done without changing the normal device setup.
- Do not collect machine fingerprints, property-ID-9 contents, PC keys,
  challenge bytes, or other machine-specific cryptographic material.

**Checkpoint:** if the BDA property is unavailable, returns an error, or
results are inconsistent, mark the predicate behavior unresolved. Do not
infer individual bit meanings or “repair” it with guessed masks.

**Rollback:** close the application/property handle and restore the normal
antenna connection. No Linux USB writes are involved.

This stage validates the vendor status interface only. It does not prove
Linux's CSPRNG session-key acceptance or Linux stream decryption.

### Stage 3 — Resolve session and command ordering before Linux writes

No hardware action is permitted at this stage until offline evidence answers:

- whether the fresh Linux CSPRNG PC-key substitute is accepted by the
  physical device;
- the exact request-0x12 / request-0x13 ordering or a defensible reason
  that the order is immaterial;
  (**Update:** the committed capture shows both `0x12` submissions before the
  first `0x13` write in one Windows session; see
  `TYPE11-SESSION-ACCEPTANCE-AND-ORDERING-2026-12-01.md`. Only the temporal
  order is established; session acceptance and the AP-key profile remain open.)
- the effective AP-key profile branch used by the Windows application.

If those cannot be resolved offline, the only acceptable next evidence is a
carefully scoped, authorized observation at the Windows Kernel Streaming
property boundary for property ID 9 and its surrounding call order. A second
USBPcap capture cannot expose property ID 9.

**Checkpoint:** no proof, no Linux initialization. Do not substitute a test
AP key, hard-code a PC key, reuse machine-specific values, or bypass the
session setup.

### Stage 4 — First Linux startup and tuner programming (future, gated)

Only after Stage 3 is closed and the user explicitly authorizes a controlled
test:

- Use one tuner, one known-good RF input, and one selected channel from the
  recovered channel table.
- Keep DVB registration and bulk streaming disabled initially.
- Execute the proven type-0x11 startup and session sequence with strict
  per-transfer status checking and bounded retries.
- Apply the selected tuner registers 5/6/7 and the final
  `EE:01=02` apply write.
- Read `EE:32` using the recovered read-only predicate with the original
  bounded retry policy. Log the raw status byte only in a local diagnostic
  capture if necessary; do not assign names to its bits.

**Checkpoint:** stop on the first failed transfer, unexpected response,
partial tuner write, failed apply, or lock predicate remaining false after
the bounded read attempts. Do not proceed to channel start.

**Rollback:** do not blindly replay a partial tuner/bridge snapshot. Stop
channel if it was started, quiesce the host reader, cancel outstanding work,
and disconnect/reconnect to return to the cold/warm baseline. Snapshot
restoration is forbidden unless a complete, validated snapshot was captured
and its validity tracked.

### Stage 5 — Channel/filter start (future, gated)

Only after Stage 4 reports a successful selected-frequency apply and the
status predicate behaves as expected:

- Reproduce the capture-backed main initialization ordering; do not use the
  separate single-PID reconfiguration ordering.
- Program filter state only from the fully reconstructed and independently
  reviewed sequence.
- Prepare all host-side bulk resources before issuing channel start `0x06`.
- Start channel zero, then verify the observed register-`0x40` run-bit
  transition. Keep the operation serialized against tune/stop/reconfigure.

**Checkpoint:** if channel start fails, the run-bit transition differs from
the capture, or bulk endpoint `0x81` does not appear, stop immediately.

**Rollback:** issue the verified channel-stop operation `0x07` only if the
channel-start state is known; stop and drain all host URBs/work; then return
to the warm baseline. Do not send speculative filter-reset or GPIO recovery
commands.

### Stage 6 — Bulk, decrypt and MPEG-TS validation (future, gated)

Collect enough endpoint-`0x81` data to validate all layers independently:

1. **USB transport:** successful bulk completions, bounded error/retry
   behavior, no unbounded resubmission, and clean cancellation on stop.
2. **Record framing:** exact 188-byte record boundaries and stable sync;
   report dropped/duplicate/trailing bytes separately rather than silently
   trimming them.
3. **Decryption:** apply the same session context used to generate request
   `0x13`; never mix contexts across sessions.
4. **MPEG-TS structure:** every accepted packet is 188 bytes and starts with
   sync byte `0x47`; adaptation-field/control values and packet lengths are
   structurally valid.
5. **Program discovery:** parse a CRC-valid PAT and at least one matching
   PMT; record program number, PMT PID, PCR PID and elementary-stream PIDs.
6. **Continuity:** track continuity counters independently per PID, accounting
   for adaptation-only packets and legal discontinuity indicators. Report
   unexplained gaps, duplicates and transport-error indicators.
7. **Service identity:** verify the expected service/program PIDs for the
   selected multiplex. A lock bit or nonempty bulk transfer alone is not
   reception success.

**Acceptance:** sustained decrypted 188-byte TS packets with stable sync,
valid PAT/PMT, expected service PIDs, and no unexplained continuity-counter
errors over a documented capture interval. Save a short sanitized sample
and machine-readable validation summary; do not publish decrypted user
content.

### Stage 7 — Stop and verify cleanup

- Stop channel using the verified stop operation.
- Stop and synchronously drain all bulk URBs and deferred completion work.
- Clear active/feed state only after transport teardown has completed.
- Verify no endpoint-`0x81` submissions remain, no worker is pending, and
  the device can disconnect/re-enumerate cleanly.
- Repeat a cold-to-warm read-only identity check.

**Checkpoint:** any teardown timeout, pending worker, URB leak, or device
that fails to return to the known warm identity blocks further experiments.

## Acceptance matrix

| Layer | Required observation | What does not count |
|---|---|---|
| Enumeration | 1738:5211 cold -> 1b80:b320 warm | Successful firmware API return alone |
| Chip identity | register-2 status 01 / ID 1152 | USB transfer completion without valid response |
| Lock indicator | successful EE:32 read and combined 0x0A predicate true | 0x0A/0x12 response byte, tuner write success |
| Tuner apply | all three selected register writes plus final EE:01=02 | Partial write block or table lookup only |
| Channel start | request 0x06 success and expected post-start register-0x40 transition | 0x06 transfer alone |
| Bulk transport | endpoint 0x81 completions and clean stop | URB submission without completion |
| Decryption | session-consistent transform yields valid record framing | CPU KAT only |
| MPEG-TS | stable 188-byte sync, valid PAT/PMT, expected PIDs, continuity analysis | 0x47 bytes in isolation or nonempty payload |

## Current result

- **Physically validated:** cold firmware upload/re-enumeration, warm chip ID,
  read-only EEPROM identity and capability diagnostics.
- **Offline reconstructed / host-tested only:** EE:32 predicate, tuner table
  and apply sequence, type-0x11 startup helpers, dynamic session derivation,
  request-0x13 values, filter/stream helpers, bulk ordering and TS parser.
- **Not physically validated:** RF lock, Linux tuner programming, request-0x13
  acceptance of a fresh CSPRNG PC key, bulk streaming, decrypted packets,
  PAT/PMT, continuity counters, service PIDs, or TV reception.

Hardware-validated receiver progress remains **30%**. This documentation and
offline analysis do not increase that percentage.
