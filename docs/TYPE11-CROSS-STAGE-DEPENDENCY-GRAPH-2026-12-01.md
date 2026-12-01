# UB320-i type-0x11 cross-stage dependency graph

Date: 2026-12-01

## Purpose and safety boundary

This note separates three stages that must not be conflated:

1. USB-side type-0x11 initialization and tuner/bridge programming.
2. Windows Kernel Streaming property-ID-9 session setup, which is above the USB layer.
3. The later request-0x13 parameter writes and host-side packet decryption.

The supplied USBPcap trace records USB control and bulk traffic. It does not
contain the 32-byte KS property-ID-9 buffer. Re-parsing that USB capture cannot
recover this upper-layer input.

This is offline static-analysis and capture correlation only. No Linux
probe/startup code, module defaults, or hardware-facing behavior is changed.
Keep enable_startup=false; no new USB writes or streaming are authorized by
this analysis.

## Dependency graph

~~~mermaid
flowchart TD
    A["Warm device ID and read-only identity"] --> B["Request 0x0C: EEPROM/config"]
    B --> C["Device-info input from EEPROM fields"]
    D["Windows HPVR application"] --> E["16-byte PC key"]
    F["Per-start challenge and AP candidate table"] --> G["KS property ID 9: first 16-byte token"]
    E --> J["KS property ID 9: second 16-byte PC key"]
    G --> I["AES round-10 key mixing"]
    H["Selected raw AP key"] --> I
    J --> I
    C --> I
    I --> K["Mixed seed and packet AES contexts"]
    I --> L["Runtime 0x13 high-byte array"]
    L --> M["20 initialization request-0x13 writes"]
    N["Type-0x11 USB startup and secondary helper"] --> O["Filter setup and opaque 0x0A fold"]
    O --> P["Conditional opaque request 0x12"]
    M --> Q["Channel start 0x06"]
    P --> Q
    Q --> R["Bulk endpoint 0x81 records"]
    K --> S["AES packet transform"]
    R --> S
    S --> T["MPEG-TS validation still required"]
~~~

The graph intentionally does not claim an exact ordering edge between the
opaque request-0x12 call and the request-0x13 block. The x64 disassembly
identifies request 0x12 in the type-0x11 initialization routine. The 0x13
routine consumes the runtime array produced by crypto derivation. Capture
timestamps place the 20 initialization 0x13 writes after the second successful
secondary-helper block and before channel start 0x06. The USB trace has no call
stack and does not timestamp the separate upper-layer KS property operation.

## Evidence and confidence

| Dependency or ordering edge | Evidence | Confidence |
|---|---|---|
| Warm device to request 0x0C config | x64 caller at VA 0x12B1F; captured 58-byte response; Linux read-only parser validates status, magic and warm VID/PID | High |
| Config fields to device-information AES input | Direct offsets +0x611, +0x5E3, +0x5E5, fixed suffix EF 00 EE FB; captured device-info block | High |
| HPVR to 16-byte PC key | Static application call chain: HPVR generator VA 0x4FBE10, object +0x13C, NsDTV2_Init, NSDEV2_SetPCKey | High |
| KS property ID 9 first half to AP validation | x64 dispatcher VA 0x15700, validator VA 0x18EE8, per-start challenge and embedded 64-entry candidate tables | High |
| KS property ID 9 second half to PC-key derivation | Application sender NsDev2.dll VA 0x1001646B; driver property contract and helper VA 0x18AD0 | High |
| Accepted property ID 9 to mixed seed and packet contexts | Direct x64 data flow through AES round-10 key extraction and bytewise sum | High |
| Mixed seed to runtime 0x13 high-byte array | Derived high bytes stored at extension +0x17EAF; repeat byte at +0x17EBE; request-0x13 routine VA 0x19185 reads these fields | High |
| 0x13 block after secondary helper | Capture: second complete 19+8 write block ends 17:54:10.144 JST; 0x13 block begins 17:54:10.498 | High for this capture |
| 0x13 block before channel start | Capture: last initialization 0x13 at 17:54:10.809; channel start 0x06 at 17:54:11.139 | High for this capture |
| 0x12 on capability-false type-0x11 branch | Static call site VA 0x16A9D, type byte 0x11, flag +0x4736A == 0; skipped only when flag is 1 | High |
| Exact 0x12 versus 0x13 ordering | No captured call stack; current notes do not correlate the two 0x12 entries to the 0x13 block | Unresolved |
| 0x06 to bulk endpoint 0x81 | Capture begins bulk-IN read sequence immediately after 0x06; static pipe-start routine | High |
| 0x06 to filter-run bit 3 | Capture records register-0x40 transition 07 -> 0F about 155 μs after 0x06; KWorld order preserved | High |
| AES output to valid MPEG-TS | Synthetic KATs only; no decrypted physical stream validated | Not established |

## Windows KS property-ID-9 contract

Property ID 9 is not a USB request. The x64 property dispatcher at VA
0x15700 accepts exactly 32 bytes when device-extension byte +0x17ECF
indicates initialized device state. It passes the two 16-byte halves separately:

- First half: an AP-key/challenge token. The validator at VA 0x18EE8 checks
  it against the per-start challenge state and one of two embedded 64-entry
  candidate tables. On success it retains the selected raw AP-key candidate.
- Second half: the HPVR-generated PC key. It is not compared against the AP
  candidate tables; it is a cryptographic input to context derivation.

The per-start challenge is seeded from Windows shared user data and expanded
through the imported C runtime PRNG. It is not a static tuner secret and is
not present in the USBPcap trace. Reconstructing the first property block
would require the exact challenge and validator transform, or an authorized
trace at the KS property boundary. The Linux driver need not reproduce the
Windows KS property transaction if it directly uses the selected raw AP key
in its own derivation path; that is a Linux design choice, not a
device-validated result.

HPVR generates the 16-byte PC key from Windows local system information.
No raw volume serial, ProductId, processor values, challenge, or generated
PC key is needed for this investigation and none is recorded here.

## Cryptographic dependency and Linux status

The vendor derives three AES-128 round-10 keys from:

1. The selected raw AP key.
2. The PC key from property-ID-9's second half.
3. The 16-byte device-information block assembled from the EEPROM response.

It adds the three round keys bytewise modulo 256 to form a mixed seed. That
seed feeds both packet-transform contexts and the dynamic request-0x13 array.
For each of the 16 parameter entries, the high byte is the bit-reversal of
one seed byte; the low byte is the bit-reversed index sequence. Four final
writes repeat the last high byte with low byte 0x1E.

The Linux implementation has a CSPRNG-backed session helper that derives the
host AES context and the 20 request-0x13 values from one fresh per-session
random 16-byte input. The same session object supplies both outputs and wipes
temporary input material. Its CPU-only KAT proves implementation consistency
against deterministic vectors. It does not prove the physical device accepts
an arbitrary random PC-key substitute.

This is a plausible Linux replacement because the Windows driver uses the
PC key as an AES input rather than validating it against an allow-list.
Hardware acceptance remains unknown. Do not describe the random replacement
as confirmed until the device accepts the 0x13 block and the resulting
physical stream passes decryption and transport-stream checks.

The supplied NsDEV.INI says DisableEncryption=0, which selects the normal
AP-key branch only if HPVR actually reads that file. The DLL supplies a
relative filename, so process working-directory resolution remains
unconfirmed. The repository contains a convenience initializer using the
candidate normal/default AP key, but it is not wired to probe or active
streaming. Its read-only device inspection and host-side derivation produce
only a provisional context. Do not program request 0x13 or start the reader
or channel until the effective profile is verified. Physical session setup
must use an explicitly confirmed AP-key branch; it must not silently assume
the supplied INI is the effective file or switch to the test branch without
evidence.

## USB-side type-0x11 path

The main x64 initialization routine at VA 0x164DC:

1. Reads register 2 and selects type 0x11 for the captured 01 11 52 response.
2. Runs the nonzero GPIO mode and the three-step type-0x11 GPIO pulse.
3. Performs the ten-attempt capability check. The captured complete USB
   responses are 00 11, so the protocol-level status check fails and the
   capability flag remains zero.
4. Calls the secondary helper. In the first top-level run the first call
   aborts after ten failures of its first EE:01=01 write; fallback GPIO
   recovery runs and a second call completes. The second top-level run's
   first helper call completes after nine failed attempts and a success on
   attempt ten.
5. The two successful helper blocks each contain 19 writes to encoded address
   byte EE, followed by eight gate-wrapped writes to encoded address byte C0.

The type-0x11 path then performs filter reset request 0x09, register-0x40
TS-input update, and writes 0x1FFF to filter words 0x41 and 0x43. Request
0x0A follows. The caller folds transfer status and its response byte into
state fields; a captured response 01 is not a tuner-lock or ready indication.
The conditional request 0x12 at VA 0x16A9D is sent only on type 0x11 when
capability flag +0x4736A is zero. Its one-byte response is ignored by the
immediate caller.

Keep the 0x0A and 0x12 meanings opaque. Do not infer tuner lock, power,
reset, readiness or RF status from their captured 01 responses.

## Captured time order

The USBPcap capture contains two top-level type-0x11 initialization runs,
identified by register-2 reads at 17:54:06.406 and 17:54:09.190 JST.

| Time (JST) | Observed USB event | What it proves |
|---|---|---|
| 17:54:06.406 | First fresh register-2 read | Start of first observed type-0x11 initialization run |
| 17:54:06.778–07.021 | Ten capability reads, all 00 11 | USB completed; capability protocol check failed |
| 17:54:07.028–07.277 | First secondary-helper call aborts | First EE:01=01 write exhausts ten attempts |
| 17:54:07.298–07.617 | GPIO recovery block | Captured fallback GPIO operations and delay sequence |
| 17:54:07.724–07.888 | Recovery helper completes | 19 EE and eight gated C0 writes finish |
| 17:54:09.190 | Second fresh register-2 read | Start of second observed type-0x11 initialization run |
| 17:54:09.567–09.809 | Ten capability reads, all 00 11 | Second protocol-level capability failure |
| 17:54:09.841–10.144 | Secondary-helper call completes | Second full 19+8 programming block |
| 17:54:10.498–10.809 | Twenty initialization 0x13 writes | Session-derived parameters; values match the x64 bit-reversal layout |
| 17:54:11.139 | Channel start request 0x06 | Channel-zero start precedes bulk-IN |
| Immediately after 0x06 | Bulk endpoint 0x81 submissions begin | USB bulk stream path is active |
| About 155 μs after 0x06 | Register 0x40 changes 07 -> 0F | Filter-run bit is set after channel start |

This chronology proves the USB-visible temporal edges in this capture. It
does not timestamp the upper-layer property-ID-9 operation, nor does it prove
the exact 0x12 versus 0x13 ordering.

## Outstanding questions and acceptance gates

1. Session input acceptance: does the warm UB320-i accept request-0x13
   parameters derived from a fresh Linux CSPRNG PC key? Only a controlled
   hardware test can answer this.
2. AP-key branch: confirm the effective HPVR profile file or independently
   validate the normal/default AP-key branch before using the Linux default
   AP key for a real stream.
3. Request-0x12 ordering and purpose: keep the request opaque; its exact
   relationship to property-ID-9 and 0x13 remains unresolved.
4. Property-ID-9 observation: if a Windows trace is needed, instrument the
   authorized KS property boundary. A second USBPcap capture cannot show it.
5. Tuner lock: establish lock from a proven register/status predicate, not
   from the 0x0A or 0x12 response.
6. Stream validation: require decrypted 188-byte MPEG-TS packets, stable
   sync, PAT/PMT, continuity counters and expected service PIDs. No current
   Linux hardware result satisfies these criteria.

## Related evidence

- docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md
- docs/USBPCAP-ANALYSIS-2026-11-29.md
- docs/KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md
- docs/PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md
- docs/OPAQUE-STATUS-REQUESTS-0A-12-ANALYSIS-2026-11-30.md
- docs/TYPE11-BRINGUP-AUDIT-2026-12-01.md
