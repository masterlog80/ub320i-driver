# UB320-i opaque one-byte request analysis: 0x0A and 0x12 (2026-11-30)

## Scope

This note records the original KWorld x64 call sites and the matching USBPcap observations for vendor requests `0x0A` and `0x12`. It deliberately does not assign functional names to requests whose firmware semantics are not established. It is static/capture analysis only; no Linux driver code or hardware commands are changed.

## Request 0x0A: one-byte query with two identified callers

The helper at VA `0x114E0` issues a vendor-IN control transfer with `wValue=0`, `wIndex=0`, and a one-byte data stage (`wLength=1`). It returns the received byte to the caller.

Two call contexts are identified:

1. A property-read path at VA `0x156A4` calls the helper and forwards the one-byte result through the upper Windows property interface.
2. The type-`0x11` initialization path at VA `0x16939` calls the same helper after filter reset request `0x09`, the channel-filter register-`0x40` update, and the writes to filter words `0x41`/`0x43`. This call site does not simply store the raw byte. It combines the common vendor-IN helper's transfer status with the received byte and writes the resulting Boolean-like value to two fields: `[rsi+0x6D0]` (one byte) and `[rdi+0x684]` (a dword).

The exact fold is:
`state_value = (transfer_status != 0) || (response_byte != 0)`.
Thus the fields are set to `1` if the control transfer reports an error **or** the received byte is nonzero; they are set to `0` only when the transfer succeeds and the byte is zero. This describes the assignment logic only; it does not establish what either field means.

### Downstream uses of the two initialization fields

The two fields assigned by the initialization call are not write-only:

- The byte at device-context offset `+0x6D0` is checked in the asynchronous transfer-error path at VA `0x11F86`, specifically when a lower helper returns `STATUS_INVALID_PARAMETER` (`0xC000000D`). If the field equals `1`, the code follows the ordinary error-state path. If it is not `1`, the code changes the transfer context's length field to `0x1000` (4096) before continuing the error handling. The field is initially set to `1` earlier in initialization, then assigned the request-`0x0A` fold result.
- The dword at device-context offset `+0x684` is read by the PID-list property handler at VA `0x16CCA`. When it equals `1`, that handler returns without calling the 32-entry PID-table writer at VA `0x15B50`; when it is not `1`, the handler constructs the 32-entry table and writes it. The same dword selects a buffer-search start offset in the state-2 callback at VA `0x17C6E`: it chooses `0x200` when the field equals `1`, otherwise the state-derived offset (`0x40` in state 2).
- The per-channel context allocator initializes `+0x684` to `1` at VA `0x12E5F`; the type-`0x11` initialization call at VA `0x16939` subsequently overwrites it using the request-`0x0A` fold. Separately, the allocator initializes `+0x680` to zero at VA `0x12E58`; the enclosing type-`0x11` initialization routine sets `r15d=1` at VA `0x1651B` and unconditionally writes that value to `+0x680` at VA `0x1698D`. It also clears the parent flag `+0x688` at VA `0x16994`.

These are concrete data-flow effects, not semantic names. The PID-list handler's nonzero `+0x680` precondition is satisfied after the type-`0x11` initialization writes it to 1. In the supplied capture, request `0x0A` succeeds and returns `01`, so the fold leaves `+0x684=1` and the PID-table writer is bypassed. This explains why the capture has no PID-table writes, but does not prove that the resulting USB stream contains every PID. The disassembly does not justify calling these fields “tuner lock”, “ready”, “filter enabled”, or “reception state”. The `+0x6D0` transfer-size/error behavior and the `+0x684` PID/buffer-scan behavior should be kept separate until the wider driver state machine is reconstructed.

The capture contains two `0x0A` submissions. Both use `bmRequestType=0xC0`, `wValue=0`, `wIndex=0`, `wLength=1`, and receive byte `01` with successful control transfers. At this initialization call site, that combination sets both fields to `1`.

What can be stated:
- It is a vendor-IN, one-byte query with zero setup fields.
- The property-read caller at VA `0x156A4` forwards the raw response; the initialization caller at VA `0x16939` folds the raw byte with transfer status as described above.
- Both captured replies are `01`, with successful USB control transfers.

What cannot yet be stated:
- Whether the byte represents readiness, lock, signal, mode, GPIO state or another device-specific property.
- Which bits have stable meaning.
- Whether a return of `01` indicates “true” or is simply the device's raw current value.

Therefore, do not use `0x0A` as a tuner-lock test or startup-success condition in Linux.

## Request 0x12: conditional type-0x11 one-byte control

The only identified x64 call site is VA `0x16A9D`. It prepares a descriptor for `bRequest=0x12` and submits it through the common vendor-IN helper at VA `0x10FC0`.

The call is conditional:
- the device-type byte at the device object is `0x11`;
- the capability flag at offset `+0x4736A` is **zero** (not equal to `1`).

The assignment and branch are explicit in the x64 disassembly. The capability helper is called at VA `0x1678B`; the caller stores `1` at `+0x4736A` when that helper succeeds and stores `0` when it fails. At VA `0x16A80`, the type-`0x11` path compares the flag against `1` and skips request `0x12` only when it equals `1`; otherwise it issues `0x12`. Therefore the captured `00 11` response, which fails the helper's required leading status byte `01`, leaves the flag at zero and explains the observed `0x12` calls.

The capture contains two request-`0x12` submissions. Both have `wValue=0`, `wIndex=0`, `wLength=1`, and response byte `01`.

The immediate caller does not test or otherwise interpret the returned data byte after the helper returns. That is consistent with an action/control request that has a one-byte IN data stage, but does not prove such a role or explain what the firmware does.

Therefore, do not rename `0x12` as “enable”, “reset”, “power”, or any other operation until more evidence is found.

## Relation to the channel-filter sequence

The type-`0x11` path contains known channel-filter operations:
- `0x09` with `wValue=0x0100` (cross-model ASV5211 corroboration: channel 0, mode 1 filter reset);
- request `0x04`/`0x05` reads/writes filter control register `0x40` and filter words;
- writes of `0x1FFF` to filter words `0x41` and `0x43`;
- request `0x0A` query at VA `0x16939`;
- request `0x12` conditional call at VA `0x16A9D`.

The ordering is relevant, but it does not establish that `0x0A` or `0x12` is part of the filter protocol itself. Keep these requests separately named and opaque until another source or a stronger KWorld call-site/data-flow analysis identifies them.

## Linux-driver boundary

`kernel/ub320i_bridge.h` now contains an exact request builder and an injected-I/O helper for both captured shapes. The host test checks the zeroed setup fields and confirms that arbitrary response bytes are returned unchanged. This is only transport serialization and raw-byte delivery; it does not assign semantics or create a caller in the driver.

The current kernel driver does not issue `0x0A` or `0x12`. Do not add either to the probe path, do not use the captured value `01` as a generic success status, and do not use either response to infer tuner lock or frontend readiness.

No USB command was sent to prepare this note.

## References

- [Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md), request helper at VA `0x114E0`, property caller at VA `0x156A4`, initialization caller at VA `0x16939`, and type-`0x11` call site at VA `0x16A9D`.
- [Protocol status](PROTOCOL-STATUS.md).
- [Bridge and stream control reconstruction](BRIDGE-STREAM-CONTROL-RECONSTRUCTION-2026-11-30.md).
