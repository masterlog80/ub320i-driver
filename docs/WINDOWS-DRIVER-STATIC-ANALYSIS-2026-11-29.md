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

## Package INF version versus embedded SYS file version

The vendor ZIP filename and the x64 INF report `1.09.10.26` (`DriverVer=10/26/2009,1.09.10.26`). These are the package/INF version identifiers. The version resource embedded in both `KWORLD_UB320i.sys` binaries reports **FileVersion/ProductVersion `1.07.06.14`**:

| Architecture | File size | Embedded FileVersion / ProductVersion | SHA-256 |
|---|---:|---|---|
| x64 | 107,136 bytes | `1.07.06.14` | `c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8` |
| x86 | 87,552 bytes | `1.07.06.14` | `65972b5f8be6320a8b10d97f69b932fe84a5a6998e0e5e63dc780089cba4dc3d` |

The user's read-only Windows query reports the installed service `KWORLDUSBDTV_DM011`, path `C:\\Windows\\system32\\Drivers\\KWORLD_UB320i.sys`, state `Stopped`, start mode `Manual`, file size 107,136 bytes and embedded `FileVersion=1.07.06.14`. The user subsequently ran `Get-FileHash` against that installed path and obtained SHA-256:

```
C6C7D0DAB199D19ED77A6AB54469EEEAE124DE322456E81F69C977FEFC8EE9D8
```

This is an exact match (case-insensitive hexadecimal comparison) for the x64 `KWORLD_UB320i.sys` extracted from the supplied vendor ZIP:

```
c6c7d0dab199d19ed77a6ab54469eeeae124de322456e81f69c977fefc8ee9d8
```

**Conclusion:** the installed Windows operational driver is byte-for-byte identical to the x64 SYS in the supplied archive. The installed driver's `Stopped` state and `Manual` start mode describe only the time of the query; they do not establish its state during the earlier USB capture.

**Important correction and resolution of the earlier `0x14` note:** the observed `1.07.06.14` file version is not evidence of a different revision from the supplied vendor binary. The ZIP/INF label `1.09.10.26` is the package version, not the embedded SYS FileVersion. The user's installed operational driver is byte-for-byte identical to the analyzed x64 SYS, as established by the matching SHA-256 above.

The capture's `bRequest=0x14` setup packet is now explained by the vendor driver's own caller path; there is no different installed SYS, second request source, or helper-side rewriting required. The key detail missed in the earlier static note is that the builder at VA `0x15E78` does **not** leave the index at zero. In mode 4 it first initializes the setup descriptor's two `wIndex` bytes to zero, then calls the copy routine at VA `0x20E60` with the **destination pointing at the low byte of `wIndex`** (descriptor offset +3), the caller buffer plus its current offset as source, and the current chunk length. The shared helper at VA `0x10FC0` then copies the resulting descriptor unchanged into the vendor-IN URB.

The captured caller chain supplies the value that overwrites this temporary zero:

- At VA `0x1A8E8`, the `DL=0` branch writes literal byte `0x01` to its one-byte local source buffer.
- It calls the retry wrapper at VA `0x1A5B8` with request selector `DL=0xEE`, `R8B=2`, one byte to copy, and mode `4`.
- The wrapper passes mode 4 to the builder at VA `0x15E78`. The builder sets `bRequest=0x14`, `wValue=0x02EE`, copies the single `0x01` byte into `wIndex` low, leaves `wIndex` high zero, and sets `wLength=1+1=2` (one leading response-status byte plus one additional response byte).
- The shared helper at VA `0x10FC0` submits this as a vendor-IN control transfer. The copied `0x01` is part of the **setup descriptor's wIndex**, not an OUT data-stage payload.

This produces the capture's exact setup bytes `c0 14 ee 02 01 00 02 00`: `bmRequestType=0xC0`, `bRequest=0x14`, `wValue=0x02EE`, `wIndex=0x0001`, `wLength=2`. The x86 builder at VA `0x11574` has the same behavior: it initializes the two index bytes to zero and then copies the caller buffer starting at the low index byte. The apparent mismatch was caused by treating the initial zero writes as the final descriptor contents and overlooking the subsequent copy.

The 22 captured submissions are all to the same warm tuner (USB bus 1, device address 8). Their four timestamp clusters contain 8, 8, 3 and 3 requests: 17:54:07.866–17:54:07.886, 17:54:10.123–17:54:10.142, 17:54:13.191–17:54:13.197, and 17:55:04.328–17:55:04.334 JST. This shape is consistent with the x64 driver's eight-operation sequence at VA `0x1AD80` (eight calls into the `DL=0` branch of `0x1A8E8`) being run twice, plus the three-call selector-5/6/7 sequence in the frequency routine at VA `0x1A78C` being run twice. This is a static call-path / capture-shape correlation, not a captured kernel call stack, so it establishes a strong fit rather than proving the reason for each invocation.

### Gate-like wrapper around encoded tuner address byte `0xC0`

The caller at VA `0x1A8E8` explains the three-transfer groups seen in the capture. The wrapper receives a device index, a one-byte register selector and a pointer to one byte of data. For device index zero it executes:

1. A mode-4 call through retry wrapper VA `0x1A5B8`: encoded address byte `0xEE`, register `0x02`, data `0x01`. This builds request `0x14` with `wValue=0x02EE`, `wIndex=1`, `wLength=2`.
2. A mode-0 call through the same retry wrapper: encoded address byte `0xC0`, the caller's selector register and one data byte. This builds request `0x03`, with the data byte in low `wIndex`.
3. A mode-0 call to encoded address byte `0xEE`, register `0x02`, data `0x00`. This builds request `0x03`, `wValue=0x02EE`, `wIndex=0`, `wLength=2`.

For nonzero device index the wrapper skips the `0xEE:0x02` pre- and post-operations and performs only the `0xC0` write. The retry wrapper at VA `0x1A5B8` calls the mode builder at VA `0x15E78`, accepts return value `1`, and otherwise waits 10 ms and retries up to ten attempts. The capture's 22 triplets all have the expected status-prefixed responses; the open/write/close operations are separated by roughly 0.8–1.2 ms.

This exact repeated bracket strongly suggests that `0xEE:0x02` controls an I²C gate/repeater for access to the device at encoded address byte `0xC0`. The control-register sequencing is direct disassembly and capture evidence; the physical bridge identity and electrical I²C waveform are not established by USBPcap alone.

The 22 triplets comprise 8 writes to `C0:00..07` twice (two identical initialization blocks), then three writes to `C0:05..07` twice (two frequency selections). The captured tuner-register bytes match the channel table: `70/67/A0` is channel 13 (473 MHz), `70/73/70` is channel 22 (527 MHz), and `70/76/10` is channel 24 (539 MHz). See [I²C gate and tuner-write reconstruction](I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md).

Do not change or replace the user's installed driver as part of this investigation.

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
| `0x02` | `0x1153C` | I²C-read-shaped vendor-IN helper: `wValue` low byte is caller address and high byte is register; `wIndex` is a caller-supplied byte; `wLength=1+read length`; requires response byte 0 to equal `1`, then copies the following bytes to the caller. The captured reads use `wIndex=0`; capability probe `wValue=0x095A` returns status `00`, so it fails the helper's success check. |
| `0x03` | `0x11630` | I²C-write-shaped vendor-IN helper: `wValue` low byte is caller address and high byte is register; it initializes `wIndex=0` then copies 1–2 caller data bytes into `wIndex` (low byte first); `wLength=data length+1`; requires response byte 0 to equal `1`. This is setup-field data, not a USB OUT data-stage payload. Direct disassembly and the capture agree; see [I²C read/write reconstruction](I2C-READ-WRITE-RECONSTRUCTION-2026-11-30.md). |
| `0x04` | `0x118B8` | Channel-filter-register read: `wValue` low byte = register, high byte = zero, `wIndex=0`, `wLength=read length+1`; response bytes after the leading status byte are copied to caller. |
| `0x05` | `0x11990` | Channel-filter-register write: low `wValue` byte = register, high byte = first data byte; subsequent data bytes are packed low-first into `wIndex`; `wLength=data length+1`. Multi-register helper `0x15BD8` chunks at up to three data bytes and advances by the actual chunk length. Independent ASV5211 code identifies register `0x40` as filter control and `0x41+` as filter words. |
| `0x06`, `0x07` | `0x112A4`, `0x11304` | One-byte vendor-IN commands; `wValue` low byte = stream channel, `wIndex=0`, `wLength=1`. KWorld resource lifecycle identifies start/stop; independent ASV5211 code corroborates per-channel firmware stream start/stop, with channel 0 mapped to endpoint `0x81` and channel 1 to `0x82`. |
| `0x08` | `0x11364` | One-byte vendor-IN GPIO masked update; `wValue` is assembled from two caller bytes, independently corroborated as low byte = value and high byte = mask; raw reply is cached in device state. |
| `0x09` | `0x11474` | One-byte vendor-IN channel-filter reset request; capture uses `wValue=0x0100`, `wIndex=0`, `wLength=1`. The channel/mode interpretation is corroborated by an independent ASV5211 implementation; exact UB320-i filter preservation behavior is not proven. |
| `0x0A` | `0x114E0` | Fixed vendor-IN query with `wValue=0`, `wIndex=0`, `wLength=1`. The property-read caller forwards the raw byte. The type-`0x11` init caller at `0x16939` sets two state fields to `1` if transfer status is nonzero or response byte is nonzero; they are set to `0` only on successful transfer with response `00`. The fields' semantic purpose remains unknown. |
| `0x12` | `0x16A9D` call site | Inline vendor-IN request with zero `wValue`/`wIndex` and one-byte data stage; conditionally issued on the type-`0x11` branch when capability flag `+0x4736A` is zero (the caller skips it only when the flag equals `1`). The flag is set to `1` on successful `0x02` capability read and `0` on failure. The immediate caller does not inspect the response byte. |
| `0x13` | `0x11B88` | One-byte vendor IN request; `wValue=(high byte << 8) | low byte`; `wIndex=0`. The captured 16-entry initialization array plus four repeated `391E` requests match the vendor routine's dynamic per-device byte array exactly. |
| `0x14` | `0x15E78` mode 4 (x64); `0x11574` (x86) | I²C write-without-STOP mode: `wValue` low byte = address byte, high byte = register; caller write data is copied into low `wIndex`; `wLength=data length+1`. The captured caller at `0x1A8E8` sends `EE:02=01`, producing `wValue=0x02EE`, `wIndex=1`, `wLength=2`. It is the gate-open phase of the 22 observed tuner-write triplets. |
| `0x17` | `0x1179C` | Register-read helper: `wValue` is the one-byte register selector, `wIndex=0`, `wLength=1+requested data length`, one-second timeout. The helper drops the first response byte and copies the rest to the caller. |
| `0x18` | `0x11854` | Fixed `wValue=1`, `wIndex=0`, two-byte vendor IN request; checks the first response byte for `1`. |

One code path at VA `0x164DC` calls the `0x17` helper for register `2`. If the two returned bytes are `16 52`, it selects device type `0x16`; otherwise it selects type `0x11`, sets the alternate-stream flag, and follows a different GPIO/stream path. The capture note's response `01 11 52` therefore matches the driver's type-`0x11` fallback branch; it is not necessarily an error or an unsupported chip ID.

### Opaque one-byte requests: `0x0A` and `0x12`

The capture contains two one-byte vendor-IN operations whose call sites can be traced but whose firmware-side meanings remain unknown. They are documented here so they are not mistaken for confirmed tuner-lock, reset or power controls.

### Request `0x0A`

The helper at VA `0x114E0` builds a vendor-IN control request with:

- `bRequest=0x0A`;
- `wValue=0`;
- `wIndex=0`;
- `wLength=1`.

It returns the one-byte response to its caller. The x64 driver calls this helper from a property-read path at VA `0x156A4`, and also during the type-`0x11` initialization path at VA `0x16939`. In the initialization path, this occurs after the channel-filter reset request `0x09`, the register-`0x40` update, and writes to filter words `0x41`/`0x43`. The caller stores/propagates the returned byte as device state; it does not expose a documented bit-field interpretation.

The capture contains two requests `0x0A`, both with zero setup values and one-byte response `01`. That value is an observed response, not a proven “ready”, “locked”, or “success” flag.

The two fields assigned by this initialization call have additional static references:
- Device-context byte `+0x6D0` is checked at VA `0x11F86` when an asynchronous transfer helper returns `STATUS_INVALID_PARAMETER` (`0xC000000D`). Value 1 follows the ordinary error path; a value other than 1 causes the transfer context length to be changed to `0x1000` (4096) before error handling continues. The field is initially set to 1 at VA `0x165D3`, then overwritten by the request-`0x0A` fold.
- Device-context dword `+0x680` is initialized to zero by the per-channel allocator at VA `0x12E58` (the source register `r13d` was zeroed at function entry). The type-`0x11` initialization routine at VA `0x164DC` sets `r15d=1` and `r14d=0`; after filter setup and the request-`0x0A` state fold, it unconditionally writes `r15d` to `+0x680` at VA `0x1698D`. Thus the PID-list handler's nonzero `+0x680` precondition is established as 1 by successful progression through this type-`0x11` initialization block; it is not permanently zero or an unknown field.
- Device-context dword `+0x684` is checked by the PID-list property handler at VA `0x16CCA`: value 1 bypasses the 32-entry PID-table writer, while a different value allows the table to be built and written. In the state-2 callback scan at VA `0x17C6E`, it selects search offset `0x200` when equal to 1, otherwise the state-derived offset (`0x40` for state 2). The allocator initially writes 1 to this field at VA `0x12E5F`; the request-`0x0A` fold can overwrite it.
- The same type-`0x11` initialization block writes zero to parent flag `+0x688` at VA `0x16994`.

These use sites do not establish a semantic name for either field. They must not be called tuner lock, ready, filter enabled or reception state without further evidence.

### Request `0x12`

There is one identified x64 call site at VA `0x16A9D`. It constructs request `0x12` inline and calls the common vendor-IN helper at VA `0x10FC0`. The call is conditional: the device-type byte must be `0x11`, and capability flag `+0x4736A` must equal zero. The capability probe stores `1` there on success and `0` on failure; the `0x16A80` comparison skips request `0x12` only when the flag equals `1`.

The capture shows two requests `0x12`, each with `wValue=0`, `wIndex=0`, `wLength=1`, and response byte `01`. The immediate caller does not test or otherwise consume that returned byte. The code/capture combination establishes the conditional request shape but does not identify the firmware-side action.

### Implementation boundary

Neither request should be used as a tuner-lock check, reset, power state or readiness probe in Linux without further evidence. The current native Linux module does not issue either request. No USB command was sent while producing this analysis.

## Static `bRequest=0x13` sequence

Within the type-0x11 initialization path, the routine at VA `0x19185` emits a 16-entry `bRequest=0x13` sequence when the capability-probe flag `+0x4736A` is zero. The low bytes of `wValue` follow the bit-reversed order `00, 10, 08, 18, 04, 14, 0C, 1C, 02, 12, 0A, 1A, 06, 16, 0E, 1E`. The high bytes are read **dynamically** from a per-device runtime array at object offset `+0x17EAF`, not from the static 32-byte constant at VA `0x289C0`. The capture records those runtime bytes as `86 B1 90 80 2C 5D 7D 40 7A 54 E2 92 7A 31 3B 39`. The routine then issues four additional operations with low byte `0x1E`; it reads the repeated high byte from object offset `+0x17EBE`, which is `0x39` in the capture, yielding four repeated `0x391E` requests.

**This sequence matches the capture exactly.** All 16 initial `wValue` values and the four repeated `0x391E` values follow the vendor routine's control flow. The earlier comparison against the static bytes `B7 DE 68 ... C4` was incorrect because those bytes are not the runtime array consumed by this loop. The 32-byte static constant is used in other parts of initialization; it must not be substituted for the dynamic per-device values.

## GPIO initialization sequence and timing

The x64 helper at VA `0x162C8` sends `bRequest=0x08` vendor IN requests and calls the millisecond delay helper at VA `0x15B04` (which converts milliseconds to a negative 100-ns relative interval and waits on a kernel event). It only performs this sequence for device index zero:

| Mode argument | Request sequence | Delays |
|---|---|---|
| nonzero | `wValue=0x0C00`, then `wValue=0xF4F4` | 80 ms, then 100 ms |
| zero | `wValue=0x0400`, then `wValue=0xF000` | 30 ms between requests |

The type-detection/initialization routine at VA `0x164DC` performs the register-2 read first, then invokes the nonzero mode. For device type `0x11`, it follows with an index-dependent three-step GPIO sequence:

- Device index zero on the captured type-`0x11` path: `wValue=0x10FF`, wait 50 ms; `wValue=0x1000`, wait 50 ms; `wValue=0x10FF`, wait 50 ms. The capture's one-byte GPIO replies are `F7`, `E7`, and `F7`.
- Nonzero device index: `wValue=0x80FF`, wait 50 ms; `wValue=0x8000`, wait 50 ms; `wValue=0x80FF`, wait 50 ms.

It then runs the `bRequest=0x02` capability probe (device index zero uses `wValue=0x095A`; nonzero uses `0x0900`) and calls the secondary helper at VA `0x1A6C4` from VA `0x167C4`. The second helper call at VA `0x16812` is conditional: it is reached only if the first helper returns failure. In that failure case, the main routine executes mode zero (`0x0400`, 30 ms, `0xF000)); for device index zero it also emits `0x0808`, waits 200 ms, executes mode nonzero again (`0x0C00`, 80 ms, `0xF4F4`, 100 ms), and calls the helper a second time. If that second call fails too, it executes mode zero again, then examines state bits at extension offset `+0x619`; when bits `0x02` and `0x10` are both set, the index-zero path issues `0x0808` and waits 1 second. The Linux implementation currently has no verified source for that Windows state byte.

The supplied capture records two ten-attempt capability-probe clusters. Each `bRequest=0x02`, `wValue=0x095A`, `wIndex=0`, `wLength=2` transfer completes at the USB layer, but returns `00 11`; the helper expects leading status `01`, so capability remains false. This result is not a USB transport error.

The capture also reveals three secondary-helper invocations across two top-level initialization runs. In the first run, the first helper invocation's `EE:01=01` write fails all ten attempts and aborts the helper. The fallback GPIO block then runs; the second invocation succeeds on attempt five of that first write, and all remaining 18 `EE` writes plus eight gated `C0` writes succeed. In the second top-level run, the first helper invocation's `EE:01=01` write fails nine times and succeeds on attempt ten, followed by the remaining 18 `EE` and eight `C0` writes. Therefore two full 19-write plus eight-write helper sequences complete in the capture; the failed first invocation must not be mistaken for a third complete programming group.

These are the exact request values, call conditions and delays visible in the static x64 path. The capture corroborates the index-zero GPIO replies and the two successful helper runs; the nonzero-index `0x80FF/0x8000/0x80FF` branch remains statically recovered but is not present in this capture. The driver uses `wValue` as a two-byte GPIO command, but the pin mapping, electrical polarity, and which transition is the physical reset edge are not established. Treat this as a recovered GPIO initialization sequence, not yet as a complete hardware reset specification. A separate helper at VA `0x13240` also issues `0xFBxx` GPIO commands under state-dependent conditions.

## Frequency selection and the 56-entry ISDB-T table

The x64 frequency-selection routine at VA `0x1A78C` scans a 56-record table in `.data` (VA `0x27610`, file offset `0x17610`). The x86 binary contains the same 672-byte table at file offset `0x13F08`. Records contain channel numbers 13–68, center frequencies 473000–803000 kHz in 6 MHz steps, and two channel-specific bytes.

The routine accepts a requested frequency within `±1000 kHz` of a table center. It loads the two channel-specific bytes and calls a shared helper three times with register selectors `5`, `6`, and `7`: selector 5 receives constant `0x70`; selectors 6 and 7 receive the two bytes from the selected channel record. The extracted table is preserved in [TUNER-CHANNEL-TABLE-2026-11-29.md](TUNER-CHANNEL-TABLE-2026-11-29.md).

The capture now correlates the three selectors with real setup packets: register 5 receives constant `0x70`, registers 6/7 receive the selected table bytes, and each individual write is bracketed by the `0xEE:0x02` gate-like sequence described above. For the captured device-index-zero path, the initial `0xC0:00..07` block is written twice and the later selector-5/6/7 channel selections match channels 22 and 24 exactly. The shared USB control helper is vendor-IN; tuner write bytes are carried in setup `wIndex`, not a USB OUT data stage. No physical I²C waveform or ACK has been captured, so retain the vendor-encoded address bytes and avoid assuming a particular 7-bit address or physical bridge identity.

## Dynamic AES inputs: Kernel Streaming property path

The supplied Presto! PVR 8.21.00 bundle resolves the application side of this property. `NsDev2.dll` calls `IKsPropertySet::Set` for property ID 9 with 32 bytes; the second half is the PC key passed from `HPVR.exe` to `NSDEV2_SetPCKey`. HPVR creates the four little-endian words from the system volume serial, CPU architecture/level/revision formula, and three numeric slices of Windows ProductId. No raw machine identifier or computed PC key needs to be shared. The driver context helper mixes the AES round-10 keys for AP key, PC key and captured device base `00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`, then constructs the mode-0/mode-1 contexts. The captured capability response selects mode-0 packet AES. See [the Presto! PVR application analysis](PRESTO-PVR-APPLICATION-ANALYSIS-2026-11-29.md).



The validator and the complete property-ID-9 input contract are now documented separately in [KS property ID 9 and packet-AES inputs](KS-PROPERTY-ID-9-AES-ANALYSIS-2026-11-29.md). The important remaining input is the second 16-byte block supplied by the Windows BDA/Kernel Streaming viewer; it is not present in the USBPcap capture.

The device-extension values used by that derivation are populated by a separate configuration read. The initialization helper at VA `0x12B1F` issues vendor-IN request `0x0C`, value/index zero, length `0x3A` (58 bytes), into the buffer at extension offset `+0x5E0`. The supplied USBPcap capture contains the successful response. Its bytes at offsets 3–4 are `1B 80`, offsets 5–6 are `B3 20`, and offsets 49–56 are eight zero bytes. Those are exactly extension offsets `+0x5E3`, `+0x5E5`, and `+0x611`, respectively. The type-0x11 derivation appends fixed `EF 00 EE FB`, producing the captured 16-byte device-information input `00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`. This recovers the device-specific portion of the derivation; the two 16-byte property-ID-9 inputs remain separate and are not present in USBPcap.

Further tracing of the caller chain identifies where the packet-AES derivation inputs enter the driver:

- The property-dispatch routine at VA `0x15700` reads a property identifier from the KS property request structure at offset `+0x10`.
- Property ID `9` takes a 32-byte input buffer. The handler passes the first 16 bytes and the second 16 bytes separately into the validator at VA `0x18EE8`.
- The validator checks the two supplied blocks against its challenge/validation state and, on the accepted path, calls the dynamic key-derivation routine at VA `0x18AD0`.
- The 32-byte property input is not a USB control-transfer payload: it is an upper-layer Windows Kernel Streaming/BDA property request handled within the driver stack. USBPcap therefore does not capture the property buffer itself.
- The derivation helper combines those two property blocks with device-state bytes `+0x611`, `+0x5E3`, `+0x5E5` and fixed `EF 00 EE FB`, producing the seed at `+0x17E9F` and the two AES contexts used by packet processing.

This narrows the remaining AES-key recovery task substantially: identify the caller/application that sends KS property ID 9 and obtain the 32-byte property value (or instrument the property boundary in an authorized Windows test environment). The uploaded USBPcap capture cannot supply this value because it records the USB bus, not the upper-layer KS property request. No additional USB capture is required for this particular missing input.

## Bulk-stream URBs, TS framing and conditional AES transform

### Bulk endpoint submission

The x64 BDA driver creates bulk-transfer URBs separately from the vendor-control helper:

- VA `0x120C0` builds `URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER` (URB function `0x09`), sets `TransferFlags=3` (IN plus short-transfer-OK), supplies the selected pipe handle, buffer and transfer length, and rounds the transfer length to a multiple of the endpoint maximum packet size. For endpoint `0x81`, the captured descriptor reports a 512-byte max packet; rounding the nominal `0x0FA0` (4000-byte) request yields `0x1000` (4096 bytes), matching the observed full completion payloads.
- VA `0x12168` allocates the IRP/MDL and submits the URB using `IRP_MJ_INTERNAL_DEVICE_CONTROL` and `IOCTL_INTERNAL_USB_SUBMIT_URB` (`0x220003`).
- VA `0x123C4` sets up two transfer contexts and completion/requeue handling.
- Completion routine VA `0x11ED0` hands completed data into the stream-processing path and schedules subsequent transfers.

This is consistent with the capture's bulk-IN use of endpoint `0x81`. The driver does not simply expose each USB completion as an MPEG-TS buffer.

### 188-byte sync recognition

The previous capture analysis searched for ordinary `0x47` sync bytes at 188-byte intervals. The driver also recognizes a second marker:

- VA `0x16F80` checks eight candidate packet starts separated by `0xBC` (188) bytes.
- Each marker may be `0x47` or `0xC7`.
- If the first three markers are all `0xC7`, the routine returns a distinct mode.
- VA `0x16FD0` scans for this eight-packet alignment. In the type-0x11 path, it can clear bit 7 at each 188-byte packet start, converting `0xC7` to `0x47`.

Consequently, the earlier statement that the raw endpoint data had no MPEG-TS sync is incomplete: the analysis must also search for `0xC7` at 188-byte spacing. The driver explicitly treats that pattern as a valid packet-sync mode.

### Which stream transform is active?

The driver selects a stream path using two separate state values:

1. The register-2 read described above selects device type `0x16` for response `16 52`, or type `0x11` for the alternate response (the capture's `11 52`).
2. During initialization, VA `0x1678B` calls the capability probe at `0x1A648`. That probe retries a vendor `bRequest=0x02` read up to ten times with 10 ms delays. For device index zero, the request uses `wValue=0x095A`, `wIndex=0`, and `wLength=2`; for the nonzero index, it uses `wValue=0x0900`. The shared `0x02` helper expects a leading status byte of `1` and returns the following byte.
3. A successful probe sets device flag `+0x4736A=1`. In the packet routine, that flag selects a byte-for-byte copy path. If the probe fails, the flag remains zero; for type `0x11`, the driver selects the alternate sync-normalization and AES path.

**The supplied USBPcap capture resolves this branch.** It contains 20 `bRequest=0x02`, `wValue=0x095A`, `wIndex=0`, `wLength=2` transactions. Each returns `00 11`. The USB control transfer itself completes successfully (USB status zero); however, the helper's expected status byte is `01`, so the capability test fails on every attempt. This is a protocol-level capability failure, not a USB transport failure. The driver therefore leaves `+0x4736A=0` and selects the alternate type-`0x11` packet-processing branch. The capture also contains `0xC7` sync bytes at 188-byte packet boundaries (apart from one 16-byte discontinuity documented in the capture analysis).

### AES packet transform used by the alternate path

The packet AES key is **not a fixed value recoverable from the static 32-byte constant at VA `0x289C0`**. The packet routine at VA `0x19AE4` uses a per-device AES context created by the dynamic key-derivation helper at VA `0x18AD0`. The helper takes two 16-byte caller-provided blocks plus three device-state bytes at object offsets `+0x611`, `+0x5E3`, and `+0x5E5`, and incorporates fixed bytes `EF 00 EE FB`. It expands AES contexts for the inputs, extracts final-round key material, adds the resulting 16-byte pieces bytewise, stores a derived 16-byte seed at object offset `+0x17E9F`, then constructs the packet AES contexts at object offsets `+0x46ED4` (mode zero) and `+0x47104` (mode one).

The routine at VA `0x1BE84` initializes AES-128 state; the mode-zero packet context dispatches through VA `0x1B72C` and its forward AES T-tables (AES encryption direction). The static 32-byte value at VA `0x289C0` is used in other initialization data, including the static code/data region that is distinct from the runtime `bRequest=0x13` array. **Do not use its first 16 bytes as the packet AES key.**

The two 16-byte primary inputs to VA `0x18AD0` originate in the driver's configuration/property path. They are not exposed as straightforward USB control payloads in this USBPcap capture. The captured `bRequest=0x13` values reveal a separate runtime array at `+0x17EAF`, not the derived AES seed at `+0x17E9F`. Consequently, the precise packet AES key/context cannot yet be reconstructed from this capture alone.

VA `0x19AE4` applies the transform to one 188-byte packet as follows:

- Bytes `0..6` are copied unchanged.
- Twelve 16-byte AES blocks are processed in place.
- Block starts are `7 + 15*i`, for `i=0..11`.
- The 15-byte stride means adjacent 16-byte blocks overlap by one byte; the previous block's final output byte is the next block's first input byte.
- The transform therefore covers the 180 new payload bytes using a one-byte chained/overlap layout. This is not ordinary AES-ECB over a packet.

If the capability probe succeeded (`+0x4736A=1`), VA `0x19AE4` copies the packet unchanged instead. If it failed, the alternate path applies the AES transform. A separate nonzero stream-mode flag can select another routine (`0x19A2C`); that branch is not yet fully reconstructed.

The former `scripts/transform_ub320i_stream.py` prototype has been removed because it incorrectly hard-coded the static `0x289C0` bytes as the active packet AES key. Use `scripts/inspect_ub320i_capture.py` for read-only PCAPNG extraction, sync-alignment and packet-header diagnostics; it deliberately does not attempt AES decryption.

## What this package adds to the reverse-engineering plan

1. **Recover the dynamic packet-AES inputs.** Obtain the 32-byte payload passed through KS property ID 9 (two 16-byte blocks) and reconstruct the contexts at `+0x46ED4`/`+0x47104`. The USBPcap capture confirms the AES branch but cannot contain this upper-layer property buffer.
2. **Validate decoded transport packets.** After recovering the exact AES context and applying the vendor packet routine, verify sync, adaptation-field lengths, continuity counters, PAT/PMT and PES structure. Current alignment/header checks are not sufficient to claim a valid TS.
3. **Finish the ASICEN initialization/control trace.** The shared capability flag now explains the conditional `0x12` request, the 16-entry dynamic `0x13` loop, and the copy-versus-AES packet branch. The firmware-side meaning of `0x0A` and `0x12` remains opaque; the remaining control ordering and response semantics still need evidence.
4. **Validate tuner lock and stream path.** Selector 5/6/7 values are correlated to the 56-entry channel table, and filter/channel start controls are mapped; identify a genuine lock indication and reconstruct the encrypted stream path before claiming reception.
5. **Complete startup/reset semantics.** Determine GPIO pin mapping, polarity, physical reset edge, the separate `0xFBxx` helper, and full retry behavior.
6. **Extend the native Linux kernel driver in guarded stages.** Preserve the verified firmware-loader/read-only-probe checkpoint; add operational helpers only after call ordering and state preconditions are settled, then validate warm enumeration, filter/tuner lock, bulk streaming and decrypted TS output on hardware.

## Safety boundary

No binaries were executed and no experimental USB requests were sent. Firmware recovery and the transfer helper were analyzed entirely offline. The image hash and vendor transfer sequence are now verified; Linux-side upload and subsequent device operation remain untested. The old `0x90/0x91` prototype remains retired and must not be used.


## Recovered BDA PID-filter property paths

Static analysis of the BDA property dispatcher identifies two distinct PID-filter operations. These operations are independent of the USBPcap capture's main streaming initialization path; the supplied capture does not show the PID-list table being programmed.

### PID-list operation: up to 32 PIDs

The top-level property dispatcher begins at VA `0x15704` and reads its
internal selector from `[r13+0x10]` at VA `0x15784`. Two distinct selectors
reach the PID paths:

- **Selector 1:** requires an even payload byte length. The dispatcher divides
  the byte length by two and calls the PID-list handler at VA `0x16C78`
  (call at `0x15894`) with the 16-bit PID count. The handler requires a
  non-null array, a nonzero per-device context state at object offset
  `+0x680`, and no more than 32 entries. The per-channel allocator writes
  zero to `+0x680` at VA `0x12E58`; the type-`0x11` initialization routine
  sets `r15d=1` at VA `0x1651B` and unconditionally writes it to
  `+0x680` at VA `0x1698D`. Thus the nonzero precondition is established
  after the type-`0x11` initialization reaches that point. The handler
  separately checks the device-context dword at `+0x684`: value 1 bypasses
  the PID-table writer, while a different value allows the table to be built
  and written. When writing is allowed, it copies the supplied values into a
  32-entry local array, zero-fills unused entries, and calls VA `0x15B50`
  with a count of 32. The allocator initially sets `+0x684` to 1 at VA
  `0x12E5F`; the request-`0x0A` state fold can overwrite it. The same
  initialization routine clears parent flag `+0x688` at VA `0x16994`.
  None of these fields has a proven semantic name.
- **Selector 2:** requires exactly eight payload bytes and calls the
  single-PID handler at VA `0x17758` (call at `0x15849`), passing the PID,
  opaque byte 2, and dword at bytes 4–7 as separate arguments.

The selector values are internal dispatcher cases in this BDA property
interface; they are not identified as public property IDs or GUID values.

The helper at VA `0x15B50` writes each entry using request `0x05`, two data bytes, and register selectors `0x00, 0x02, 0x04, …, 0x3E`. It copies each PID's high byte first into the bridge register payload, then the low byte. It aborts on the first failed register write; no retry is performed. For nonzero channel index, the common helper sets bit 7 of the register selector. This defines a 32-slot PID table spanning register pairs `0x00..0x3F`, directly below filter control register `0x40`.

The pure Linux parser `ub320i_pid_list_property_parse()` decodes selector-1
payloads as little-endian 16-bit values, preserves all 16 bits, and zero-fills
unused entries in its fixed 32-slot result. It validates an even payload
length and the 32-entry maximum, and leaves its output unchanged on invalid
input. It deliberately does not enforce the parent-context state at
`+0x680`, write the PID table, or alter channel/reader state.

The Linux helper `ub320i_transport_program_pid_filter_table()` reproduces
the separate 32-entry write shape with zero fill and no invented retries.
Host tests verify the exact 32 request values, high-byte-first payload,
zero-fill behavior, channel-one selector bit, validation and first-error
abort. The generic `ub320i_transport_bridge_write_block()` also reproduces
the `0x15BD8` chunk-at-most-three and optional all-zero-chunk-elision
behavior used by the 65-byte saved-table restore path.
`ub320i_transport_read_pid_filter_snapshot()` reproduces the single
request-`0x04` read of 65 bytes from registers `0x00..0x40`. These are
transport primitives only and remain disconnected from the probe and all
production stream paths.

### Single-PID reconfiguration operation

A separate property dispatcher accepts an 8-byte payload and calls VA `0x17758`:
- bytes 0–1: 16-bit PID, masked with `0x1FFF`;
- byte 2: copied into per-channel state at offset `+0x3B4`; its meaning is unknown;
- byte 3: not directly consumed by this handler;
- bytes 4–7: 32-bit value. The handler derives `ceil(value / 5)`, clamps it to 40, and substitutes 1 for zero, storing that result at per-channel offset `+0x3B8`. Its semantic meaning is not established.

The handler also requires its parent device context and channel state. Its observed sequence is:

1. Send channel stop request `0x07`.
2. Call the Windows stream-resource cleanup routine at VA `0x125F0`; a nonzero cleanup result aborts with failure.
3. Read exactly 65 bridge bytes from registers `0x00..0x40` into a per-channel saved image at extension offset `+0x3C4`. This read result is not checked at this call site. The containing device allocation is `0x47548` bytes and is zero-filled by helper VA `0x21210` at VA `0x12E45` before its fields are initialized, so the snapshot storage starts as zero. That does not make it a valid hardware snapshot: a failed read leaves zero or stale data, and no validity flag is checked by the Windows recovery path.
4. Issue request `0x09`; its mode argument is derived from a separate context byte, not from the 8-byte payload.
5. Write the masked PID to slot zero through VA `0x15B50` (register pair `0x00/0x01`). The caller does not branch on this helper's return value here.
6. Read register `0x40`; on read success, OR bits 0 and 3 (`0x09`) into the existing value and write it back. The write result is not checked at this call site.
7. Initialize per-channel bookkeeping and clear a 188-byte buffer.
8. Call VA `0x16268`, which prepares eight host reads of nominal size `0x0FA0` and then issues request `0x06`. If this start helper fails, the property handler returns failure; otherwise it marks the channel active.

The preceding sequence is a separate BDA property/reconfiguration operation, not the normal `0x164DC` initialization path. In particular, this property path sets the TS-input and run bits together **before** invoking the reader/channel-start helper, whereas the captured main initialization path starts the reader/channel and then sets the run bit. Do not combine those different call orders into one Linux startup sequence.

The 65-byte image is per-channel state, not a universal table constant. The callback/state branch at VA `0x17960` uses a state field at per-channel offset `+0x3AC`, an active marker at `+0x3A8`, and counters at `+0x3BC` and `+0x3C0`. When that active marker is exactly 1, the common recovery path restores this saved image; no validity flag for the snapshot is checked in the reconstructed path. Although the containing allocation is zero-initialized, the initial snapshot-read status is ignored and the Windows recovery path has no validity check. Linux must therefore track snapshot validity explicitly and must not restore after a failed or absent snapshot. This is a conservative Linux safety requirement, not a claim that the Windows driver implements such a guard.

The per-channel extension record is `0x11C` bytes, indexed from extension `+0x3A8 + channel * 0x11C`. Its recovered fields are: active marker at `+0x00`; state dword at `+0x04`; producer and consumer counters at `+0x14` and `+0x18`; 65-byte saved bridge image at `+0x1C`; and 183-byte buffered result at `+0x62`. This places the channel-zero snapshot at extension `+0x3C4` and buffer at `+0x40A`, matching the direct field references. `ub320i_callback_channel.h` represents this layout with opaque reserved spans and host compile-time offset assertions.

The state-1 copy helper at VA `0x17960` copies the calculated length from extension `+0x40A` to the caller's buffer. It then stores the four bytes at caller-buffer offsets `+1`, `+2`, `+3`, and `+4` from extension offsets `+0x40C`, `+0x40B`, `+0x40E`, and `+0x40D`, respectively. The returned length is written as a 32-bit value through the separate output-length pointer. This ordering is represented by `buffer_overlay[0..3]` in `ub320i_callback_recovery.h`. The bounds-checked `ub320i_callback_buffered_result_copy()` helper copies the slice with `memmove()` and applies the four overlays only when source/destination capacities are sufficient. It supports overlapping source/destination ranges and remains disconnected from live callbacks.

- **State 1:** under the per-channel lock, it calculates a buffered byte count from the low nibble of byte `+0x40B` and byte `+0x40C`: `((+0x40B & 0x0F) * 256) + +0x40C + 3`. The count is capped at `0xB7` (183) and at the caller's requested length. It copies that many bytes from the per-channel buffer at `+0x40A`, returns the count and four adjacent metadata bytes, then enters the common active-channel handling below.
- **State 2:** if counters `+0x3BC` and `+0x3C0` match, it returns state 2 with a zero byte count. If they differ, it copies the newer counter into `+0x3C0` and calls helper VA `0x1AEDC`. A true result returns state 2 with a zero byte count. A false result changes `+0x3AC` to state 4 and enters the common active-channel handling.
- **Other states:** skip the state-1 delivery and state-2 predicate branches and enter common active-channel handling with a zero byte count.
- **Common active-channel handling:** if active marker `+0x3A8` is not 1, it returns the current state. If it is 1, it sends `0x07`, releases the old reader, issues `0x09` with mode derived from the parent-device byte at offset zero, restores the saved 65-byte image through VA `0x15BD8` (chunks of at most three bytes, skipping all-zero chunks), and calls VA `0x16268` to allocate a new reader and issue `0x06`. On successful restart it clears the parent active flag at `+0x688` and channel active marker at `+0x3A8`. Cleanup or restart failure returns error code 5.

Helper VA `0x1AEDC` returns false immediately for nonzero channel. For channel zero, it invokes the generic request-`0x02` register-read wrapper for encoded address `0xEE`, register `0x32`, one data byte. The wrapper retries up to 10 times, with a 10 ms delay between failed attempts. The helper returns true only if the read succeeds and `(value & 0x0A) == 0x0A`. Its individual bit meanings remain unknown, but the BDA signal-statistics property table establishes its high-level role: the SignalPresent (property ID 2) and SignalLocked (property ID 3) handlers both call this helper and return its boolean result.

The `KSPROPSETID_BdaSignalStats` GUID `1347D106-CF3A-428A-A5CB-AC0D9A2A4338` has five registered property handlers in the Windows driver:
- Property ID 0, SignalStrength, handler VA `0x151A8`: validates the channel context and writes `0` to the output. Windows therefore does not provide a nonzero signal-strength measurement.
- Property ID 1, SignalQuality, handler VA `0x1520C`: calls VA `0x1AF28`, writes its calibrated 0..100 result as a ULONG, and returns success.
- Property IDs 2 and 3, SignalPresent and SignalLocked, share handler VA `0x15284`, which calls VA `0x1AEDC` and writes its boolean result.
- Property ID 4, SampleTime, handler VA `0x15304`: returns `100` (milliseconds).

The Linux DVB frontend now reflects this mapping: it reports `FE_HAS_SIGNAL | FE_HAS_LOCK` from the shared predicate, exposes the 0..100 quality value through `read_snr` scaled to the DVB relative 0..65535 range, and intentionally leaves `read_signal_strength` unset because the Windows property returns zero.

This is a callback-driven state/recovery path, distinct from both the normal `0x164DC` initialization path and the initial 8-byte single-PID property handler. The saved image must not be treated as a universal Linux startup table.

The pure branch policy is implemented in `kernel/ub320i_callback_recovery.h`. The mock-only `ub320i_callback_handler.h` wires the state-1 copy, state-2 counter/predicate path, and common recovery executor together. The state field is retained as a full 32-bit value, matching the original DWORD comparison. The handler remains uncalled from live stream callbacks. The channel-zero predicate transport wrapper is in `kernel/ub320i_callback_predicate.h`; it uses the retrying request-`0x02` read at encoded address `0xEE`, register `0x32`, then applies the `0x0A` mask. It remains uncalled from any production path. It also implements and host-tests the state-1 buffered-length formula (three-byte addition, maximum `0xB7`, caller-length cap) and the helper's read-success/`0x0A` predicate. The predicate bits are left unnamed; no request-`0x02` retry or USB operation is implemented. The recovery sequence is represented by `kernel/ub320i_callback_executor.h`, a host-tested, callback-injected executor. It follows the reconstructed order but applies a conservative fail-stop policy: it quiesces the host reader even if request `0x07` fails, aborts before reset/restore/restart on old-resource cleanup errors, treats a potentially partial snapshot restore as terminal, and releases a newly prepared reader if request `0x06` fails. It has no USB/URB implementation or production caller; the snapshot remains per-channel runtime state rather than a fixed configuration.

The original Windows handlers have object-state and property-dispatch preconditions not represented by the Linux transport primitives. The Linux read/write helpers remain uncalled from probe, startup, PID-list programming and stream lifecycle. No USB PID writes have been tested on the physical UB320-i.
