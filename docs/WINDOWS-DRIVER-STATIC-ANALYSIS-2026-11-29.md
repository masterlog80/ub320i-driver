# Original KWorld Windows driver package: static analysis (2026-11-29)

## Scope and handling

The user supplied `Driver_UB320i_V1.09.10.26.091026.zip`. The archive was opened and its files were extracted for **static inspection only**. No EXE, SYS, installer, or driver binary was executed. No USB device was connected or sent commands as part of this analysis.

The uploaded archive is 2,924,162 bytes and has:

- SHA-256: `ec2b76149905b67fdbb365e71628d72b5f6ba6b0be175296e529785aee26e770`
- Git blob SHA-1: `680a9327afbcb1a2f5dff78a99c4f38295607950`

The Git blob SHA-1 matches the ZIP currently stored at `driver/Windows/Driver_UB320i_V1.09.10.26.091026.zip` on `main`. This verifies that the local attachment and repository archive are byte-identical; it does not establish the package's publisher authenticity or signing trust.

The ZIP contains 94 entries and expands to 5,739,783 bytes. It includes x86 and x64 driver payloads, INF files, catalog files, setup utilities, and language resources.

## Driver package identity and two-stage binding

Both x86 and x64 INF files identify the package as version `1.09.10.26`, dated `10/26/2009`.

The installation configuration explicitly describes two device states:

| Device state | USB ID | Driver package component | INF role |
|---|---|---|---|
| Cold / firmware-loader state | `VID_1738&PID_5211` | `AS11Loader.sys` | ASV5211 USB DTV firmware download driver |
| Warm / operational state | `VID_1B80&PID_B320` | `KWORLD_UB320i.sys` | KWorld UB320-i BDA driver |

The x64 and x86 `TVDrv.ini` files repeat this pairing: `AS11Loader.sys` is installed for `1738:5211`; `KWORLD_UB320i.sys` is listed as the possible/operational driver for `1b80:b320`.

This is strong static confirmation of the two-stage device identity already observed in the USB capture and Linux inventory. It also means the cold device's lack of bulk IN endpoints is consistent with the loader stage; the BDA driver is intended for the warm identity.

## BDA / DirectShow integration

The operational INF installs `KWORLD_UB320i.sys` as a kernel driver and registers Windows BDA/Kernel Streaming interfaces. It declares two capture filters and two tuner filters:

- Capture 0: `{AC179165-0681-4B9C-8857-7BA82518E8BE}`
- Tuner 0: `{A1486531-F3F4-4787-B1BC-9FE41ED69417}`
- Capture 1: `{E34950F3-AD2F-4E49-AA88-E085AD7E65E3}`
- Tuner 1: `{E8323385-8A0D-40D3-8464-A92E17884426}`

The INF associates these with the Windows BDA receiver-component and network-tuner categories and gives them friendly names `KWORLD_DM011 BDA Digital Capture_0/_1` and `KWORLD_DM011 BDA Digital Tuner_0/_1`.

The x64 operational SYS imports routines from `ntoskrnl.exe`, `ks.sys`, `BdaSup.SYS`, and `USBD.SYS`, including USB configuration parsing/creation and USB version discovery. This is consistent with a Windows Kernel Streaming/BDA mini-driver, not a simple user-mode USB protocol wrapper.

The two filter pairs do not by themselves prove two physical tuners or two simultaneously usable reception paths. Their exact pin topology and runtime behavior need disassembly and/or graph inspection.

## Binary inventory and hashes

The following x64 payloads were identified:

| File | Size | SHA-256 |
|---|---:|---|
| `Data/x64/AS11Loader.sys` | 58,880 | `cc3bd4b4d7b032f6b6850d3443c54dd5ea67ccd5831671c990eeef2748061340` |
| `Data/x64/KWORLD_UB320i.sys` | 107,136 | `c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8` |
| `Data/x64/AS11Loader.inf` | 2,069 | — |
| `Data/x64/KWORLD_UB320i.inf` | 8,217 | — |

Both SYS files are native Windows PE drivers. Their embedded PDB paths identify separate Asicen/KWorld build trees dated by their path names:

- Loader: `16-asicen_usbloader_driver_separate_20090727`
- Operational BDA driver: `1_3seg_20091026`

These PDB paths are build metadata, not source code and not proof of the original source tree's availability.

## Firmware payload location: resolved

The archive contains no standalone file whose name ends in `.fw` or `.bin`. The firmware is instead embedded in encoded form inside the `.data` section of both `AS11Loader.sys` architecture variants. The exact 16 KiB payload, decoding procedure, and hash verification are documented in [the firmware recovery section below](#embedded-firmware-payload-recovered-and-verified).

The loader reads its own driver image using the registered `ImagePath`; the registry and Service Control Manager evidence is recorded in the following section. The separate marker/hash logic in that self-image parser appears to validate or process the driver image, but its precise digest scope remains unresolved. This does not prevent the embedded firmware payload from being recovered and independently SHA-256-verified.

## Loader self-image integrity marker: follow-up findings

The user queried the Windows registry and Service Control Manager without changing system state:

- `HKLM\SYSTEM\CurrentControlSet\Services\AS11Loader` has `ImagePath` = `REG_EXPAND_SZ \SystemRoot\System32\Drivers\AS11Loader.sys`.
- `sc.exe qc AS11Loader` reports a demand-start kernel driver with the same binary path.
- `HKLM\SYSTEM\CurrentControlSet\Services\AsicenUSBLoader` contains only `DebugLevel=1` and `TrapEnable=0` under `Parameters`.
- `sc.exe qc AsicenUSBLoader` returns error 1060 (service does not exist).

This resolves the path ambiguity for that Windows installation: the loader's `ImagePath` resolves to `AS11Loader.sys` itself. The loader's file-reading path therefore reads its own driver image. It is not evidence of a separate external firmware path.

Further x64 disassembly and byte inspection establish:

- The 8-byte marker `00 00 12 13 20 07 CD D7` is at file offset `0x3290`, corresponding to RVA/VA `0x13290` in the x64 image; it lies in the `.data` section.
- The 32 bytes immediately after the marker in x64 are `33b58f74be89ce0d8a9ced4765ae7d669350ff22b3f5106cd1c7bb6ac0306027`.
- The x86 marker is at file offset `0xD5E0` and is followed by a different 32-byte value: `171064727e82ffe08e755c18fa008fba2527e30e988d3295de5c1a702a9a0957`.
- The parser scans file data read in `0x1000`-byte chunks, compares candidate positions against the 8-byte marker, and, on a match, zeroes the following `0x20` bytes in the in-memory file buffer. This is directly visible in the x64 disassembly: the comparison length is 8 and the subsequent zeroing length is 32.
- The routine at x64 address `0x113B8` has the structure of SHA-256 compression (16 big-endian input words, message schedule and round operations). A separate update routine feeds data into that context from the file-processing path.

A simple independent SHA-256 calculation over each complete SYS file with only the 32-byte post-marker field zeroed does **not** match the 32-byte value stored after the marker. Therefore, do not label that field as a verified whole-file SHA-256 digest. The hash scope, any additional normalization/input, and whether this is an integrity check or another record field remain unresolved. The marker-plus-32-byte layout is evidence of a structured record, not proof that it contains firmware bytes.

The checked-in `firmware/ub320i.fw` is not stored as a contiguous plaintext range in either loader binary. The loader has a separate encoded 16 KiB firmware region, recovered below. The marker's 32-byte field and SHA-256-like file-validation path remain a separate unresolved integrity mechanism; they are not required to recover the embedded firmware payload.

## AS11Loader driver model, firmware recovery and USB transfer path

### Driver lifecycle

Static disassembly of the x64 driver's entry and dispatch setup shows:

- `DriverEntry` at `0x10308` assigns `DriverUnload` to `0x1047C`.
- It installs `AddDevice` at `DriverObject->DriverExtension->AddDevice` (`0x1119C`).
- It installs the power IRP handler at `MajorFunction[IRP_MJ_POWER]` (`0x1196C`).
- It installs the PnP IRP handler at `MajorFunction[IRP_MJ_PNP]` (`0x10488`).
- It does not install a custom `IRP_MJ_DEVICE_CONTROL` handler. The loader is a PnP filter driver, not a conventional user-facing IOCTL device interface.
- `AddDevice` calls `IoCreateDevice` with a `0x4240`-byte device extension and attaches it to the existing device stack using `IoAttachDeviceToDeviceStack`.

The PnP start path reads and processes the driver's own `ImagePath`. The user's read-only Windows registry query confirmed `AS11Loader` is the installed demand-start service and its `ImagePath` is `\\SystemRoot\\System32\\Drivers\\AS11Loader.sys`. The separate `AsicenUSBLoader` key contains only `DebugLevel=1` and `TrapEnable=0`; it is not an installed service.

### Embedded firmware payload: recovered and verified

The 16 KiB firmware is embedded in the `.data` section as an encoded 16 KiB blob. Static disassembly shows the PnP path processes it in 16-byte blocks:

1. Read 16 bytes from the embedded data range.
2. Subtract one from each byte modulo 256.
3. Apply AES-128 block decryption using the loader's expanded key schedule.
4. Write the 16-byte result into the device-extension staging buffer.
5. Repeat for all 1,024 blocks.

The x64 image uses:

- Payload file offset: `0x72D0` (length `0x4000`).
- Adjacent global `wIndex` word at file offset `0x72C0`: little-endian `0x55DC`.
- AES-128 key: `277883a707d748ed8e12abfb89ccbd77`.
- Cipher mode: AES-128-ECB, one independent 16-byte block per iteration.

The x86 image contains the same complete encoded 16 KiB blob byte-for-byte at file offset `0x55D8`; its adjacent `wIndex` word is at `0x55D0`. Both architecture variants decrypt to the same 16,384-byte firmware image.

**Verification result:** the recovered firmware SHA-256 is:

```
46d0b61554f436516445a8aafbc7114de434cc7d13a8bc964cb870d68c090967
```

This exactly matches the SHA-256 previously measured by the user for the checked-in `firmware/ub320i.fw`. The image provenance against this original vendor package is therefore verified by a reproducible cryptographic digest match. The extracted bytes also begin with 8051-like code/data patterns, consistent with a device firmware image, but the SHA-256 match is the decisive evidence.

A safe offline extractor has been added as `scripts/extract_firmware.py`. It supports both x86 and x64 `AS11Loader.sys`, validates the PE architecture, `.data` bounds, encoded prefix and adjacent `wIndex`, decrypts the payload, and refuses to write output unless the expected SHA-256 matches. It requires Python's `cryptography` package. It does not access USB or load any driver.

### USB transfer helper and exact request construction

The PnP path calls the helper at `0x11068` four times after decrypting the complete firmware into the device-extension staging buffer.

The helper constructs an `URB_FUNCTION_VENDOR_DEVICE` request:

- URB length: `0x88`.
- URB function: `0x17` (Windows URB function; **not** the USB setup packet's `bRequest`).
- Transfer-buffer length: the segment length passed by the caller.
- Transfer-buffer pointer: staging-buffer base plus `wValue`.
- USB setup `bRequest`: the segment's `0xAB` or `0xAC`.
- USB setup `wValue`: the segment offset.
- USB setup `wIndex`: the global word `0x55DC`.

The helper submits the URB down the USB device stack with internal IOCTL `0x220003` (`IOCTL_INTERNAL_USB_SUBMIT_URB`). It waits on a kernel event if the IRP is pending and returns the URB status. The existing USBPcap capture's vendor OUT setup packets corroborate `bmRequestType=0x40` and the request/value/index fields.

| Segment | USB `bRequest` | `wValue` / firmware offset | Length | `wIndex` |
|---:|---:|---:|---:|---:|
| 1 | `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| 2 | `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| 3 | `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| 4 | `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

These four transfers total 10,240 bytes. They are deliberately non-contiguous slices of the 16 KiB decoded image; do not replace them with a single contiguous 16 KiB transfer. In the disassembly, the caller propagates the return value of the final segment; the return values from the first three helper calls are not visibly checked at those call sites.

The PnP path therefore explains both the original firmware blob and the four successful Windows USB OUT transfers. The previous assumption that the image was absent from the vendor package was incorrect: it was present in encoded form.

### Reproducing the extraction

From the repository root on Ubuntu:

```bash
sudo apt install unzip python3-cryptography
unzip -p driver/Windows/Driver_UB320i_V1.09.10.26.091026.zip \
  Data/x64/AS11Loader.sys > /tmp/AS11Loader.sys
python3 scripts/extract_firmware.py /tmp/AS11Loader.sys \
  --output /tmp/ub320i-recovered.fw
sha256sum /tmp/ub320i-recovered.fw
```

Expected SHA-256: `46d0b61554f436516445a8aafbc7114de434cc7d13a8bc964cb870d68c090967`.

Use `Data/x86/AS11Loader.sys` instead to verify the x86 variant. No driver install, firmware upload or USB request is part of this extraction procedure.

## Operational BDA driver's vendor-control helper and request builders

The x64 `KWORLD_UB320i.sys` contains a shared vendor-control helper at VA `0x10FC0`. It allocates a vendor-device URB of length `0x88`, sets URB function `0x17`, sets `TransferFlags=1` (`USBD_TRANSFER_DIRECTION_IN`), and copies the five-byte setup descriptor into `Request`, `Value`, and `Index`. It sets the transfer length and buffer, submits the URB with internal IOCTL `0x220003`, waits for a pending completion, and returns the URB status. This is a vendor **IN** control helper; the driver may prefill its receive buffer, but those bytes are not an OUT data stage. This matches the capture's `bmRequestType=0xC0` vendor IN requests. Microsoft documents the direction flag as device-to-host when set ([URB structure](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/usb/ns-usb-_urb_control_vendor_or_class_request)).

The request-builder routines provide more precise fields than the earlier request-family notes:

| USB `bRequest` | x64 routine | Static setup/response behavior |
|---|---:|---|
| `0x02` | `0x1153C` | `wValue` from two caller bytes; `wIndex` from a caller byte; `wLength=1+payload length`; expects response byte 0 to be `1`, then copies remaining response bytes to caller. |
| `0x03` | `0x11630` | `wValue` from two caller bytes; `wIndex=0`; `wLength=1+payload length`; preloads the receive buffer, then expects response byte 0 to be `1`. Because the common URB helper sets IN direction, do not describe the preloaded bytes as a proven USB OUT payload. |
| `0x04` | `0x118B8` | Bridge-register family; `wValue` includes an address/direction bit; `wIndex=0`; response bytes after the first status byte are copied to caller. |
| `0x05` | `0x11990` | Paired bridge-register family; `wValue` includes an address/direction bit; `wIndex=0`; used by a helper that iterates over two-byte register/value entries. Exact semantic direction still needs correlation. |
| `0x06`, `0x07` | `0x112A4`, `0x11304` | One-byte vendor IN requests; `wValue` comes from a caller argument and `wIndex=0`. The capture's zero-valued `wValue` start/stop calls fit these builders. |
| `0x08` | `0x11364` | One-byte vendor IN request; `wValue` is assembled from two caller bytes; the returned byte is cached in device state. |
| `0x13` | `0x11B88` | One-byte vendor IN request; `wValue=(high byte << 8) | low byte`; `wIndex=0`. This packing matches the shape of the captured 16-bit value sequence, but register/value byte roles are not yet proven. |
| `0x14` | `0x15E78` mode 4 | Generic vendor IN request; `wValue=(high byte << 8) | low byte`; the x64 builder sets `wIndex=0`, uses a two-second timeout, and transfers `1+payload length` bytes. **The capture's repeated `0x14` packets have `wIndex=1`**, so the captured path is not fully reconciled with this builder. |
| `0x17` | `0x1179C` | Register-read helper: `wValue` is the one-byte register selector, `wIndex=0`, `wLength=1+requested data length`, one-second timeout. The helper drops the first response byte and copies the rest to the caller. |
| `0x18` | `0x11854` | Fixed `wValue=1`, `wIndex=0`, two-byte vendor IN request; checks the first response byte for `1`. |

One code path at VA `0x13240` calls the `0x17` helper for register `2` and expects the two returned bytes to be `16 52`; otherwise it records `0x11` as the mismatch result and follows a GPIO-control branch. The earlier capture note reports a `0x17`, `wValue=2` response of `01 11 52`. That observation does not match the expected `16 52` in this code path. Do not hard-code the chip ID or reset sequence until the exact capture event/call path is reconciled.

## Frequency selection and the 56-entry ISDB-T table

The x64 frequency-selection routine at VA `0x1A78C` scans a 56-record table in `.data` (VA `0x27610`, file offset `0x17610`). The x86 binary contains the same 672-byte table at file offset `0x13F08`. Records contain channel numbers 13–68, center frequencies 473000–803000 kHz in 6 MHz steps, and two channel-specific bytes.

The routine accepts a requested frequency within `±1000 kHz` of a table center. It loads the two channel-specific bytes and calls a shared helper three times with register selectors `5`, `6`, and `7`: selector 5 receives constant `0x70`; selectors 6 and 7 receive the two bytes from the selected channel record. The extracted table is preserved in [TUNER-CHANNEL-TABLE-2026-11-29.md](TUNER-CHANNEL-TABLE-2026-11-29.md).

This strongly supports a three-register tuner programming sequence and recovers the exact channel lookup values. However, the common vendor-control helper is IN-direction, and the `0x14` `wIndex` mismatch above remains unresolved. Treat the table values and helper arguments as static facts; do not yet assume they are transmitted as a conventional I²C OUT payload. The gate/open/close operation and actual on-wire write serialization still need to be reconciled with the capture.

## What this package adds to the reverse-engineering plan

1. **Trace the operational BDA driver.** Map its USB request construction, reset/initialization, I²C gate and tuner writes, bridge setup, pipe start/stop, and stream read path against the existing USBPcap session.
2. **Understand the capture graph.** Determine why the Windows application displayed live video while the captured endpoint `0x81` bytes did not show conventional 188-byte MPEG-TS sync. The BDA driver may expose a transformed or framed stream to Kernel Streaming; the INF's filter/pin declarations are a useful starting point, not proof of the transformation.
3. **Reconstruct startup and tuning.** Identify reset polarity/timing, chip-ID validation, demodulator gate operations and the full 56-entry tuner table.
4. **Implement and test Linux userspace bring-up.** Use the now-verified image and exact four-segment transfer layout, then confirm warm enumeration and command semantics on hardware.
5. **Keep all conclusions evidence-labelled.** Static disassembly and hash verification are strong evidence for firmware recovery; operational request semantics still require disassembly/capture correlation.

## Safety boundary

No binaries were executed and no experimental USB requests were sent. Firmware recovery and the transfer helper were analyzed entirely offline. The image hash and vendor transfer sequence are now verified; Linux-side upload and subsequent device operation remain untested. The old `0x90/0x91` prototype remains retired and must not be used.
