# Presto! PVR 1Seg application and UB320-i key derivation (2026-11-29)

## Scope

The user supplied a static binary bundle from the installed **Presto! PVR (1Seg) 8.21.00** installation. The bundle was inspected offline. No EXE, DLL, OCX, or other supplied Windows binary was executed.

Installed application location reported by the user:

`C:\Program Files (x86)\NewSoft\Presto! PVR (1Seg)`

Main executable: `HPVR.exe`.

Relevant module: `NsDev2.dll`. Additional BDA/DirectShow modules include `NsDTV2.dll`, `TVCap.dll`, and `NsPlay.dll`.

The installed Windows operational driver SHA-256 separately confirmed by the user is identical to the x64 `KWORLD_UB320i.sys` from the original vendor archive. See [the driver analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

## Application-side property ID 9 sender

The `NsDev2.dll` routine at VA `0x1001646B` calls `IKsPropertySet::Set` using the driver's property-set GUID and property ID `9`, with a 32-byte data block. This matches the property dispatcher in `KWORLD_UB320i.sys`.

The two 16-byte halves have different roles:

- First 16 bytes: an AP-key/challenge validation token derived by the application using the AP key and the 16-byte challenge obtained from driver property ID 13.
- Second 16 bytes: the PC key previously installed into `NsDev2.dll` global storage by `NSDEV2_SetPCKey`.

The application therefore supplies a 32-byte property buffer, but its second half is not a random capture-only value: it is a deterministic 16-byte PC key built by `HPVR.exe` from local Windows machine identifiers.

## AP key selection

The normal/default AP key in `NsDev2.dll` (selected by the supplied `NsDEV.INI` value `DisableEncryption=0`, subject to the documented working-directory caveat) is:

`07 44 B8 6E BF 99 46 72 BD CB 76 38 D9 86 F0 98`

The test AP key is:

`EB E9 8C 50 46 32 4C 1B B5 12 9D 7A 92 D6 36 BC`

The DLL initializes the profile filename to the literal `NsDEV.ini` and calls `GetPrivateProfileIntA("Test", "DisableEncryption", 0, "NsDEV.ini")`. This is a relative filename, so Windows resolves it against HPVR's process current working directory; the binary does not establish that it is resolved relative to the DLL directory. The user-provided `NsDEV.INI` reports `DisableEncryption=0`, which selects the normal/default branch when that is the file actually read. The process working directory has not been confirmed, so the reported file is strong configuration evidence but not definitive proof of the effective value.

The driver's embedded 64-entry AP candidate tables and validator match both AP-key branches. For each branch, candidate zero XOR the driver's fixed 16-byte mask equals the corresponding application AP key. The property ID 13 challenge is used to validate the first property block; once the AP branch is known, the raw AP key for packet-context derivation is known without retrieving or sharing the transient challenge.

## PC key generation in HPVR.exe

The routine at HPVR VA `0x4FBE10` builds the 16-byte PC key as four 32-bit values, serialized little-endian:

1. Windows system-volume serial number, obtained by resolving the Windows directory and calling `GetVolumeInformationA`.
2. A CPU-derived word:
   `6474 * (wProcessorArchitecture + 1) * (wProcessorLevel + 1) * (wProcessorRevision + 1)`, modulo 32 bits, from `GetSystemInfo`. The architecture input is the low 16-bit word of the first `SYSTEM_INFO` union field.
3. `atoi(ProductId.Left(5)) * atoi(ProductId.Right(5))`, modulo 32 bits.
4. `_ftol(atof(ProductId.Mid(10, 7)))`, converted to a 32-bit word. The `Mid` arguments are zero-based start offset 10 and length 7.

The ProductId is read from the Windows NT CurrentVersion registry key. The generated 16 bytes are stored in the HPVR object at offset `+0x13C` and passed to `NSDEV2_SetPCKey`. The analysis does not require the user to disclose the system-volume serial, ProductId, generated PC key, or any other raw identifier. A local-only helper can calculate this value in memory.

These inputs are Windows-specific. There is no evidence that Linux `/etc/machine-id`, DMI data, filesystem UUIDs, or other Linux identifiers are equivalent. However, the kernel's property-ID-9 path does not validate the second 16-byte block against an allow-list: it uses that block as an AES input. A fresh random 16-byte value per initialized device session is therefore a plausible Linux alternative, provided the driver consistently derives both the device's dynamic `0x13` parameters and the host packet contexts from the same value. This remains a hypothesis until host-side vectors and real stream validation confirm it; see [the PC-key and Linux session-key analysis](PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md).

## Driver-side packet-context derivation

The x64 driver helper at VA `0x18AD0` receives the selected raw AP key, raw PC key, and three device-information fields. It creates AES-128 encryption schedules for three 16-byte blocks:

1. Selected AP key.
2. PC key.
3. A device-information base block assembled from the captured `bRequest=0x0C` response.

For the supplied capture, the 58-byte identity response is:

`01 AE 36 1B 80 B3 20 4B 57 6F 72 6C 64 20 20 20 20 49 53 44 42 2D 54 20 55 42 33 32 30 2D 69 20 20 55 42 33 32 30 2D 69 20 49 52 20 20 20 20 20 00 00 00 00 00 00 00 00 00 06`

The driver copies the QWORD at device-subcontext offset `+0x611), the WORD at `+0x5E3), and the WORD at `+0x5E5), followed by fixed bytes `EF 00 EE FB`. The captured bytes at those fields give the exact 16-byte base block:

`00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`

For each of the three blocks, the driver takes the final (round-10) 16-byte AES-128 encryption round key. It adds the corresponding three bytes modulo 256 to form a 16-byte mixed seed at device-extension offset `+0x17E9F`. This is the actual key material from which the driver builds the two stream contexts:

- Mode 0 at `+0x46ED4`
- Mode 1 at `+0x47104`

The captured capability response for `bRequest=0x02`, `wValue=0x095A` is `00 11`, so the capability flag remains clear and the captured type-0x11 stream takes the AES processing branch. The stream routine at VA `0x19AE4` calls the mode-0 context at `+0x46ED4`; mode 0 dispatches to the driver's AES block-encryption implementation.

The packet operation preserves bytes 0–6, then processes twelve 16-byte AES blocks at 15-byte strides. Each block after the first uses the previous block's last output byte as the first input byte and consumes 15 new source bytes. This one-byte overlap is part of the vendor transform and must not be replaced by ordinary independent AES-ECB blocks.

## Current state and remaining input

The property-ID-9 protocol, AP-key branches, PC-key generation formula, device-specific base block, round-key mixing, and packet transform selection are now statically traced.

The user-provided `NsDEV.INI` reports `[Test] DisableEncryption=0`; this points to the normal/default AP-key branch, subject to the process-current-directory caveat above. No machine identifiers or generated key need to be shared.

The Windows PC key can be calculated locally without printing or transmitting it. For Linux, a per-session random key is a plausible alternative because the driver consumes the second block as a derivation input rather than validating it. That alternative has not been tested on hardware. The resulting stream must pass MPEG-TS structural checks before it can be claimed as valid.

## Safety

Static inspection only. No supplied Windows binary was executed, no driver was changed, and no USB command was sent.
