# Kernel Streaming property ID 9 and packet-AES inputs (2026-11-29)

## Summary

The type-0x11 stream path selected by the 2026-11-29 USBPcap session does not decrypt packets from USB data alone. The Windows BDA driver accepts a 32-byte Kernel Streaming property-ID-9 buffer. It validates the first 16-byte block against one of two 64-entry candidate tables using a per-device challenge state, then combines the selected internal candidate with the second 16-byte property block and device-state fields to derive the packet-AES contexts.

The viewer executable and adjacent application DLLs have now been inspected. The application source of the second block is identified: `HPVR.exe` generates a deterministic 16-byte PC key from Windows system information and ProductId substrings, then passes it through `NsDTV2.dll` to `NsDev2.dll`.

## Property dispatch

The property dispatcher is at x64 VA `0x15700`. It reads the property ID from offset `+0x10) of the Kernel Streaming property request structure.

For property ID 9:

- The input length must be exactly `0x20` (32 bytes).
- Device-extension byte `+0x17ECF` must indicate that the device-side state is initialized.
- The first 16 bytes are passed to the validator at VA `0x18EE8`.
- The second 16 bytes (pointer `input + 0x10`) are passed separately to the key/context derivation helper at VA `0x18AD0`.
- On successful validation, the driver copies the full 32-byte input into device extension offset `+0x17ED0`.

This is a Windows Kernel Streaming/BDA property request above the USB control-transfer layer. Its buffer is therefore not expected to appear as a USB setup packet or USB bulk payload in the supplied USBPcap capture.

## Application-side source and resolved context inputs

The supplied Presto! PVR 8.21.00 binaries identify `NsDev2.dll` as the application-side sender of Kernel Streaming property ID 9. Its routine at VA `0x1001646B` calls `IKsPropertySet::Set` with a 32-byte buffer: the first 16-byte half is the AP-key/challenge token, and the second half is the PC key supplied by `HPVR.exe` through `NSDEV2_SetPCKey`.

The driver context helper at VA `0x18AD0` uses the raw selected AP key, the raw PC key, and a 16-byte device-information base block. The captured `bRequest=0x0C` 58-byte response gives that block exactly:

`00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`

For each of the AP key, PC key, and base block, the driver expands an AES-128 encryption schedule and extracts the final 16-byte round key. It adds the three round keys bytewise modulo 256 to form the mixed seed at device-extension offset `+0x17E9F). It builds mode-0 and mode-1 contexts from that seed. The captured capability response `00 11` selects the mode-0 AES packet path, which processes twelve 16-byte blocks at 15-byte strides per 188-byte packet.

`HPVR.exe` generates the 16-byte PC key from Windows local identifiers: the system-volume serial, the low 16-bit architecture field plus processor level/revision from `GetSystemInfo`, and three numeric slices of the registry ProductId (`Left(5)`, `Right(5)`, and `Mid(10, 7)`). The full four-word formula and call chain are documented in [the PC-key derivation analysis](PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md). The user-provided `NsDEV.INI` reports `[Test] DisableEncryption=0`, indicating the normal/default AP-key branch if that is the file actually read. The DLL passes a relative filename to `GetPrivateProfileIntA`, so the effective file depends on HPVR's process current working directory; that directory has not been confirmed. See [the Presto! PVR application analysis](PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md).

## Per-device challenge state

During initialization, the driver seeds the imported C runtime `srand` function from the 64-bit value read at `KUSER_SHARED_DATA + 0x14`, then calls imported `rand` eight times and combines the results into 16 bytes at device-extension offset `+0x4`.

For this device session, the type-0x11 alternate path is selected and the validator uses this per-start 16-byte state while checking the first property block. The state is generated on each driver initialization; it is not a fixed constant in the firmware or USB capture.

## First 16-byte block: validation against embedded candidates

Validator VA `0x18EE8` searches two embedded 64-entry tables:

- First candidate table: VA `0x280B0` (RVA/file mapping in the x64 image: file offset `0x180B0`).
- Alternate candidate table: VA `0x284B0` (file offset `0x184B0`).

Each candidate is 16 bytes. For the captured type-0x11 path (device-extension byte `+0x3 != 0`), the validator XORs a candidate with the per-device 16-byte state and passes the result through helper VA `0x19C20` before comparing it with the first 16 bytes supplied by the application. The zero-valued `+0x3` path uses a different direct comparison branch.

On a match, the validator records which candidate/table branch succeeded and retains the selected 16-byte intermediate for the subsequent derivation call. Thus, the first block is not simply a fixed 16-byte secret copied from the USB data stream. Reconstructing the exact block requires reproducing the per-start state and the candidate transform, or obtaining the application's property call.

## Second 16-byte block and derivation helper

The second property block is passed to helper VA `0x18AD0`. The helper also receives:

- the selected 16-byte candidate/intermediate from the validation path;
- device-state bytes at extension offsets `+0x5E3` and `+0x5E5`;
- device-state data beginning at extension offset `+0x611`;
- fixed bytes including `EF 00 EE FB`.

The helper constructs cryptographic material and derives the contexts later stored at device-extension offsets `+0x46ED4` and `+0x47104). These contexts are consumed by the type-0x11 bulk-packet transform at VA `0x19AE4`.

The second 16-byte property block is essential to the transform, but it is not independently validated against the AP candidate tables. After the first block succeeds, the driver uses the second block as the second AES-128 key input in the context derivation. The source is now confirmed: HPVR generates the Windows PC key at VA `0x4FBE10`, stores it at object offset `+0x13C`, and passes it through `NsDTV2_Init` to `NSDEV2_SetPCKey`. The four-word formula and its Linux implications are recorded in [the PC-key derivation analysis](PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md).

## Relationship to the captured stream

The USBPcap capture shows:

- The `bRequest=0x02` capability probe returns `00 11`, not the leading status `01` expected by the driver helper. The probe therefore leaves the fast-path flag clear.
- The type-0x11 alternate path and its AES packet transform are consequently selected.
- Bulk endpoint `0x81` contains the vendor's `0xC7` sync framing, but raw packet-header diagnostics are not valid MPEG-TS validation until this AES transform is reproduced.

The packet transform itself is unusual: it preserves bytes 0–6 and processes twelve 16-byte blocks at 15-byte strides (one byte overlap) within each 188-byte packet. Do not replace it with normal AES-ECB or the retired prototype.

## Evidence boundary and next input

The property contract, application source of the PC key, and driver-side use of both halves are now statically traced. The second block is not a fixed authorization token; it is an AES input that changes the mixed seed, stream contexts, and dynamic `0x13` values.

A random 16-byte per-device-session PC key is consequently a plausible Linux design, as long as the same value is used to derive both the `0x13` device parameters and the host packet contexts. The Linux runtime now has a CSPRNG-backed initializer that wipes the random input after deriving the session. This remains unvalidated against the physical device; no hardware stream has been decoded with a replacement key. Keep `enable_startup=false` while GPIO roles and polarity remain unresolved. No additional Windows binaries or captures are needed for the current static-analysis stage.

## Safety

All findings here come from static disassembly of the supplied vendor SYS and offline USBPcap analysis. No binaries were executed, no experimental USB requests were sent, and no firmware was uploaded.
