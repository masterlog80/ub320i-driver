# Type-0x11 session acceptance and ordering evidence plan

Date: 2026-12-01

## Executive findings

This note separates three questions that must not be conflated:

1. **Does the Windows property handler validate the second 16-byte PC-key block?**
   Static analysis says no independent allow-list or equality check is applied to
   that half. After the first 16-byte AP/challenge token passes validation, the
   second 16-byte block is consumed as an AES-128 input by the context derivation.
2. **Does that prove the tuner accepts a fresh Linux CSPRNG session key?**
   No. It proves the Windows driver-side property validation does not treat the
   second block as a fixed credential. It does not prove that the resulting
   request-0x13 values configure the physical device successfully or that the
   corresponding Linux decrypt context produces a valid stream.
3. **Is the order between request 0x12 and request 0x13 known?**
   No. The available notes identify the request-0x12 call site and the request-0x13
   emitter, and the USB capture places the 0x13 writes before channel start 0x06.
   They do not yet contain a direct caller/callee edge or instruction-level
   trace proving the relative order of 0x12 and 0x13.

No hardware-facing code or defaults are changed by this document.

## 1. Property-ID-9 contract and what “acceptance” means

The application-side call chain is statically reconstructed:

- HPVR generates a 16-byte PC input and passes it through NsDTV2 to NsDev2.dll.
- NsDev2.dll calls `IKsPropertySet::Set` for property ID 9 with a 32-byte buffer.
- The first 16 bytes are the AP-key/challenge token.
- The second 16 bytes are the PC-key input.
- The driver dispatcher at VA `0x15700` selects property ID 9; the validator at VA
  `0x18EE8` validates the first half against its challenge/candidate state.
- On the accepted path, the helper at VA `0x18AD0` uses the AP candidate, the
  second 16-byte block, and the device-information block as three AES-128 inputs.
  It mixes their final round keys and derives both packet contexts and the
  dynamic request-0x13 values.

The second half is therefore **cryptographically significant but not independently
validated as a credential**. The second half is not compared against the AP-key
candidate tables. A fresh random value is a reasonable Linux replacement for
HPVR's machine-derived value at the software interface, provided one value is
used consistently for the entire initialized session.

That static conclusion does not prove device-side acceptance. The device receives
derived request-0x13 values, not the raw PC key. A successful USB control transfer
only proves that the control transaction completed; it does not prove that the
firmware accepted the parameters, that the host used the matching AES context,
or that decrypted output is valid MPEG-TS.

### Terminology for future reports

Use these separate terms:

- **Property accepted:** property ID 9 passed the Windows driver's first-half
  challenge validation and the derivation helper ran.
- **Session derived:** the host generated one session context and the corresponding
  dynamic request-0x13 array from the same inputs.
- **Device configured:** all required control operations completed with expected
  protocol responses and no known configuration failure.
- **Stream decrypted:** endpoint-0x81 records transformed with the matching
  session context pass record framing and sync checks.
- **Reception validated:** decrypted output contains valid PAT/PMT, expected
  service PIDs and defensible continuity-counter behavior.

Do not use “key accepted” as shorthand for all five.

## 2. Request-0x12 / request-0x13 ordering: current evidence boundary

The current static/capture evidence establishes:

- Main type-0x11 initialization begins at VA `0x164DC`.
- Request 0x12 is constructed inline at VA `0x16A9D`, conditional on device type
  0x11 and capability flag `+0x4736A == 0`. The immediate caller does not inspect
  the returned data byte.
- The request-0x13 emitter is at VA `0x19185`. It emits 16 dynamic entries from
  extension offset `+0x17EAF`, then four repeated entries using the byte at
  `+0x17EBE`.
- The capture contains 20 request-0x13 writes between 17:54:10.498 and
  17:54:10.809 JST, before channel start 0x06 at 17:54:11.139 JST.
- The capture also contains two request-0x12 transactions, but the currently
  consolidated notes do not provide an instruction-level caller trace that
  establishes the exact edge between the request-0x12 call and the request-0x13
  emitter.

The statement “0x12 is before 0x13” must therefore remain **unproven**. The fact
that the 0x12 call site is textually earlier in the main initialization routine,
or that the request numbers differ, is not evidence of runtime order. Likewise,
the 0x13-before-0x06 edge is supported by the capture; it does not imply an
ordering edge with 0x12.

A source-backed resolution requires either a direct disassembly/control-flow
reference from the 0x164DC routine to the 0x19185 emitter or a runtime trace
that records both execution markers in one Windows session.

### Update: temporal order observed in the committed capture

The committed capture (`capture/ub320i-full-session.pcapng`) contains the
request timestamps needed to answer the *temporal* question, without any
Windows tracing. `scripts/list_ub320i_control_requests.py` lists vendor-IN
setup packets for the warm device (USBPcap address 8); `tests/
test_ub320i_control_order.py` pins the results below. Times are seconds from
the first control setup packet in the capture.

| Time (s) | Vendor request | Note |
| --- | --- | --- |
| 41.461 / 41.462 | `0x0A`, `0x12` | first initialization pass |
| 43.718 / 43.719 | `0x0A`, `0x12` | second initialization pass |
| 43.846 | `0x02` read | |
| 43.915 - 44.226 | 20 x `0x13` | the only initialization-time `0x13` block |
| 44.555 | `0x06` | channel start |

Observed facts, and their limits:

- Both `0x12` submissions occur before the first `0x13` write, and no `0x12`
  occurs after it. In the pass that issues `0x13`, the device saw
  `0x0A`, `0x12`, a `0x02` read, then the 20 `0x13` writes, then `0x06`.
- The first pass issues **no** `0x13` at all, so the capture contains no
  `0x13` that precedes a `0x12`.
- This is an observed temporal order in one Windows session on the
  capability-false branch (the same branch the Linux probe reports on the
  tested board). It is **not** a proof of a caller/callee edge or of the
  behavior on other branches, and it says nothing about whether the device
  accepts a Linux-generated session. Those questions in section 1 remain open.

Practical consequence: when Linux reproduces the captured main initialization
it should preserve this observed order (`0x0A`, `0x12`, then the `0x13` block,
then `0x06`) rather than treating the order as unknown.

## 3. Minimal privacy-preserving Windows trace

This is a proposed observation-only procedure for an authorized Windows test
environment using the existing KWorld driver and Presto! application. It is not
a request to dump property data, machine identifiers, or cryptographic material.

### 3.1 User-mode property boundary

The application-side call site is documented at NsDev2.dll VA `0x1001646B`,
where the code calls `IKsPropertySet::Set`. Microsoft documents this method as
taking a property-set GUID, property ID, instance pointer/length, and property
data pointer/length. The 32-byte property value itself must not be inspected or
logged.

At the call instruction, use a user-mode debugger only after verifying the
loaded NsDev2.dll image base and confirming the breakpoint is immediately before
the indirect `Set` call. On Windows x64, the first four integer/pointer
arguments are in RCX, RDX, R8 and R9; the remaining arguments are on the caller's
stack. For this seven-argument COM call (including `this`), the property ID is
in R8 and the data length is the seventh argument. At a caller-side breakpoint
before the call, that seventh argument is at `[rsp+30h]`; verify the actual
instruction and stack setup before relying on the offset.

Record only:
- event sequence number or debugger timestamp;
- thread ID;
- property ID (expected 9);
- data length (expected 32);
- HRESULT after return, if the call is instrumented at both entry and return.

Do **not** dump RCX/RDX/R9, the stack arguments containing pointers, the pointed-to
buffer, or any memory around the property data. Do not use a full process dump.

A breakpoint command can emit a fixed marker and the two scalar values, then
continue automatically. WinDbg supports breakpoint command strings, `.printf`,
and `gc`; see the Microsoft debugger documentation linked below. The exact
command should be prepared only after the actual instruction boundary and
argument layout are confirmed.

### 3.2 Kernel call-order markers

In a separate authorized kernel-debugging session, map the static driver
addresses to the loaded image correctly before setting any breakpoints. The
addresses in the analysis notes are disassembler virtual addresses; determine
the PE preferred image base and runtime load base rather than blindly adding
the listed values.

Record marker-only events at:
- property dispatcher VA `0x15700` (optionally record the scalar property ID
  read from request offset `+0x10`, but never the request buffer);
- property-ID-9 validator VA `0x18EE8`;
- request-0x12 call site VA `0x16A9D`;
- request-0x13 emitter VA `0x19185`;
- channel-start helper VA `0x112A4` when request 0x06 is issued.

Each breakpoint should print only a fixed label, a monotonic event counter or
timestamp, and (where useful) the current thread identifier. It must not dump
registers, stack memory, device-extension contents, request buffers, or AES
state. Correlate the marker order with the USBPcap trace from the same run.

This trace can answer whether property ID 9, request 0x12, request 0x13, and
channel start occur in the observed order without exposing either 16-byte
property block. If the exact 0x12/0x13 order still cannot be inferred because
the breakpoints are not reached on the same path, report that limitation rather
than extrapolating.

### 3.3 Effective AP-key profile

The supplied `NsDEV.INI` says `[Test] DisableEncryption=0`, which selects the
normal/default AP-key branch **if it is the file HPVR actually reads**. The DLL
passes the relative name `NsDEV.ini` to `GetPrivateProfileIntA`; the process
working directory therefore matters.

Resolve this without disclosing the key:
- observe HPVR's current working directory;
- observe the resolved path opened for `NsDEV.ini` (for example, with a
  narrowly filtered Process Monitor trace);
- record only the integer returned by `GetPrivateProfileIntA` for
  `Test / DisableEncryption`.

Do not collect the INI file wholesale, dump the AP-key bytes, or publish the
candidate table. If the effective return value is not 0, document which branch
was selected and stop using the default-key assumption in Linux until the
profile is resolved.

## 4. What static analysis can and cannot conclude

| Question | Current conclusion |
|---|---|
| Is the second property block an AP-key credential? | No; the independent AP/challenge validation applies to the first block. |
| Is the second block used cryptographically? | Yes; it is a separate AES-128 input to the mixed-seed derivation. |
| Does the Windows driver compare it against a fixed candidate list? | No such comparison is present in the reconstructed validator path. |
| Is a random Linux value plausible? | Yes, as a replacement input to the software derivation. |
| Has a physical UB320-i accepted the Linux-generated request-0x13 values? | Not validated. |
| Is request 0x12 before request 0x13? | Not proven by the currently documented static/capture evidence. |
| Is request 0x13 before channel start 0x06? | Yes, in the supplied capture. |
| Is the effective AP-key profile confirmed? | Not yet; the supplied INI says 0, but the relative path's effective resolution is unconfirmed. |

## 5. Smallest meaningful physical acceptance experiment

No physical test is authorized or performed by this note. When the offline call-order
and profile questions are resolved, the smallest meaningful experiment for the
Linux random-session hypothesis is **not** merely sending request 0x13 and
checking USB status.

A controlled end-to-end test would require:
1. one physical UB320-i, one known-good RF input and one known receivable channel;
2. one fresh CSPRNG session input retained privately for that single device session;
3. the exact, evidence-backed type-0x11 initialization order and dynamic request-0x13
   values derived from that same input;
4. a successful tuner-frequency apply and the read-only `EE:32` status observation;
5. channel start and endpoint-0x81 collection using the existing bounded,
   ordered teardown design;
6. host decryption using the same session context that generated request 0x13;
7. successful 188-byte record framing, stable normalized TS sync, CRC-valid PAT
   and matching PMT, expected service PIDs, and continuity-counter analysis.

A true `EE:32` predicate is useful status evidence but is not proof of key
acceptance. USB transfer completion is not proof of device configuration.
Nonempty bulk data is not proof of decryption. A synthetic KAT is not proof of
physical acceptance.

Hard-stop on the first unexpected control response, partial setup, failed
frequency apply, absent lock indication, missing endpoint-0x81 data, framing
failure, or invalid TS tables. Do not register the production DVB frontend or
enable automatic startup as part of this first experiment. Preserve
`enable_startup=false` outside the explicitly controlled test.

## 6. Current project safety/status

- `enable_startup=false` remains the default.
- No Linux request 0x12 or 0x13 is issued by probe.
- No tuner programming, filter writes, channel start, bulk streaming, or DVB
  frontend registration is activated by probe.
- The CSPRNG session helper and CPU KAT remain offline-only.
- Physical cold firmware upload, warm re-enumeration, chip identity, read-only
  EEPROM identity and capability diagnostics remain the only Linux hardware
  validation milestones.
- Hardware-validated receiver progress remains **30%**.

## References

Repository evidence:
- [Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md)
- [Presto! PVR application analysis](PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md)
- [KS property ID 9 and packet-AES inputs](KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md)
- [HPVR PC-key derivation and Linux session-key assessment](PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md)
- [Type-0x11 cross-stage dependency graph](TYPE11-CROSS-STAGE-DEPENDENCY-GRAPH-2026-12-01.md)

Microsoft documentation:
- [IKsPropertySet::Set](https://learn.microsoft.com/en-us/windows/win32/directshow/ikspropertyset-set) — method arguments and property-data length.
- [IKsPropertySet interface](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ksproxy/nn-ksproxy-ikspropertyset) — user-mode KS property interface.
- [WinDbg breakpoint syntax](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/breakpoint-syntax)
- [WinDbg bp/bu/bm commands](https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/bp--bu--bm--set-breakpoint-)
- [WinDbg .printf](https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/-printf)
- [WinDbg gc](https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/gc--go-from-conditional-breakpoint-)
