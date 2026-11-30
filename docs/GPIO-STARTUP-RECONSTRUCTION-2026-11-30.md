# UB320-i GPIO startup reconstruction (2026-11-30)

## Purpose and safety boundary

This note reconciles the GPIO request fields in the original KWorld UB320-i Windows driver with an independent implementation of the ASICEN ASV5211 control protocol. It is a static-research result; it does not add GPIO operations to the Linux module and does not authorize an experimental USB transaction.

The UB320-i currently reaches the warm-device state and the Linux driver reads chip ID `11 52`. The kernel module still performs no GPIO, `0x13`, I²C, bridge, pipe, tuning or stream operation.

## Direct UB320-i evidence

Static analysis of the supplied x64 `KWORLD_UB320i.sys` establishes:

- The common vendor-control helper at VA `0x10FC0` sets vendor-IN transfer direction.
- The GPIO caller/helper at VA `0x11364` uses USB `bRequest=0x08`, assembles `wValue` from two caller bytes, and receives one byte that is cached in device state.
- The request has `wIndex=0` and a one-byte data stage. No USB OUT payload is used for this operation.
- The startup caller at VA `0x164DC` invokes the helper at VA `0x162C8` around the chip-type decision and performs further type- and device-index-dependent GPIO calls.
- The function at VA `0x13240` is registered as the AVStream `KSDEVICE` SetPower callback. Its `0xFBxx` GPIO requests belong to Windows device-power transitions, not the normal startup sequence.

The original Windows driver therefore establishes the direction, request ID, pair-of-bytes input shape, one-byte reply and call ordering. It does not, by itself, explain the electrical meaning of the pair or map bits to UB320-i pins.

## Independent ASV5211 cross-check of the packed word

The public [`asicen-userland` implementation](https://github.com/Khronos31/asicen-userland/tree/ed215c847979634245fb6a189c582831c462cf44) targets different PLEX USB tuner boards using an ASICEN bridge; its README lists those model IDs rather than the UB320-i. It is therefore a cross-model reference, not a UB320-i board profile.

Its [GPIO builder](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/src/write_protocol.cpp) constructs the request as:

- vendor IN (`bmRequestType=0xC0`),
- `bRequest=0x08`,
- `wValue = value | (mask << 8)`,
- `wIndex=0`,
- `wLength=1`.

The builder's `setup_word(value, mask)` writes the value into the low byte and mask into the high byte. The companion [protocol definition](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/include/asicen/protocol.h) assigns request `0x08` to GPIO and defines vendor-IN direction. Its [hardware validation log](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/HARDWARE-VALIDATION.md) records real `c0:08` transfers using the same value/mask convention, with different one-byte replies (for example `ff`, `f7`, `77`, and `67`). It explicitly does not treat the raw GPIO reply as the I²C-style status byte.

This independently supports the interpretation:

```text
wValue[7:0]  = GPIO value
wValue[15:8] = GPIO mask
```

Confidence is high for the generic ASV5211 command encoding because it matches the KWorld helper's two-byte `wValue` construction and the independent implementation. It is not proof that every electrical GPIO role or board-level polarity is shared by the PLEX products and UB320-i. The one-byte response must be retained as raw diagnostic data, not rejected unless it equals `0x01`.

## Decoding the KWorld startup values

Using the cross-model value/mask interpretation, the recovered `wValue` constants decode as follows. “Value” and “mask” below describe the packed GPIO operation only; they do not name a pin function.

| KWorld `wValue` | Value (low byte) | Mask (high byte) | Static call-site timing |
|---:|---:|---:|---|
| `0x0C00` | `0x00` | `0x0C` | Followed by 80 ms delay |
| `0xF4F4` | `0xF4` | `0xF4` | Followed by 100 ms delay |
| `0x10FF` | `0xFF` | `0x10` | In the captured type-0x11, device-index-zero three-step sequence; 50 ms after each call |
| `0x1000` | `0x00` | `0x10` | Middle step of the captured device-index-zero sequence; 50 ms after call |
| `0x80FF` | `0xFF` | `0x80` | First/last step for nonzero device index; 50 ms after each call |
| `0x8000` | `0x00` | `0x80` | Middle step for nonzero device index; 50 ms after call |
| `0x0400` | `0x00` | `0x04` | Mode-zero helper; 30 ms between its two calls |
| `0xF000` | `0x00` | `0xF0` | Second mode-zero call |
| `0x0808` | `0x08` | `0x08` | Device-index-zero path; followed by 200 ms wait |

The x64 startup flow recovered from VA `0x164DC` and helper VA `0x162C8` is as follows. The index-zero values below are corroborated by the USBPcap capture, including the returned raw GPIO bytes:

1. Read register 2 and branch on the returned chip type.
2. Invoke the mode-nonzero GPIO helper. The helper emits `0x0C00`, waits 80 ms, emits `0xF4F4`, then waits 100 ms only for device index zero; for a nonzero device index this helper performs no GPIO transfer.
3. For the non-`0x16` path (the captured device is type `0x11`), run the device-index-dependent pulse group:
   - device index zero: `0x10FF`, 50 ms; `0x1000`, 50 ms; `0x10FF`, 50 ms;
   - nonzero device index: `0x80FF`, 50 ms; `0x8000`, 50 ms; `0x80FF`, 50 ms.

   The capture records the index-zero GPIO reads as `10FF → F7`, `1000 → E7`, and `10FF → F7`. Other captured helper values include `0C00 → 03`, `F4F4 → F7`, `0400 → F3`, `F000 → 03`, and `0808 → 0B`. These are raw one-byte GPIO results, not a fixed success code.
4. Run the capability probe (`bRequest=0x02`; index zero uses `wValue=0x095A`, nonzero uses `0x0900`). It retries up to ten times and expects leading response status `0x01`. The supplied capture's twenty index-zero responses are all `00 11`; this is a protocol-level unsupported result, not a USB transfer failure.
5. Call the secondary startup helper at VA `0x1A6C4`. If it succeeds, the main routine skips the fallback GPIO block and continues to its later initialization path.
6. Only if that helper fails, run mode zero (`0x0400`, wait 30 ms, then `0xF000`); for device index zero, issue `0x0808`; wait 200 ms; run mode nonzero again (`0x0C00`, 80 ms, then `0xF4F4`, 100 ms); then call the secondary helper again at VA `0x16812`.
7. If the second helper also fails, run mode zero again. A final `0x0808` / 1-second branch depends on state bits at Windows extension offset `+0x619`; Linux has no verified source for that state byte.

The secondary helper is therefore called twice in the main routine's control flow, but the second call is conditional on the first call failing. Individual vendor operations use up to 10 attempts with 10 ms intervals; a failed operation aborts its current group. The `0xFBxx` helper at VA `0x13240` is separately identified as the AVStream SetPower callback and must not be interpreted as a normal-startup step.

## Capture corroboration of startup and power-control paths

The original 2026-11-29 USBPcap capture confirms two complete executions of the secondary helper's programming groups, but the first helper invocation of the first top-level run aborts before any group is completed:

- At 17:54:07.028–17:54:07.277 JST, the first run's initial `0xEE:0x01=0x01` write is attempted ten times. All ten responses begin with `0x00`, so the helper aborts immediately.
- The driver then executes the fallback GPIO sequence at 17:54:07.298–17:54:07.617: `0x0400`, `0xF000`, `0x0808`, a 200 ms wait, `0x0C00`, and `0xF4F4`.
- The second helper invocation begins at 17:54:07.724. Its first `0xEE:0x01=0x01` write fails four times and succeeds on attempt five. The remaining 18 writes to `0xEE` follow at 17:54:07.834–07.865; the eight gate-wrapped writes to `0xC0` follow at 17:54:07.866–07.888.
- A second top-level run begins with a fresh register-2 read at 17:54:09.190. Its first helper invocation starts at 17:54:09.841; the first `0xEE:0x01=0x01` write fails nine times and succeeds on attempt ten. The remaining 18 `0xEE` writes and eight gated `0xC0` writes complete at 17:54:10.091–10.144.

In total, there are three helper invocations: one aborts on its first operation after ten failures, and two complete all 19 `0xEE` plus eight `0xC0` writes. The two capability-probe clusters each contain ten completed `0x02 / 0x095A` transfers returning `00 11`, not a USB transport error.

The same capture contains a separate `0xFB07` GPIO request at 17:53:31.908 JST with raw reply `0x07`. Static registration in the KSDEVICE_DISPATCH SetPower slot identifies this as the Windows power callback path; it is not another item in the normal startup list.

The capture confirms the USB request sequence and responses. It still does not reveal GPIO pin names, electrical polarity, physical reset role, or the Linux runtime-power-management equivalent.

## What this does and does not establish

Established or strongly corroborated:

- GPIO request direction is vendor IN, not vendor OUT.
- Request is `0x08`, `wIndex=0`, `wLength=1`.
- The two bytes are most consistently interpreted as low-byte value and high-byte mask.
- The one-byte response is raw GPIO-operation output/readback; it is not a universal `status=1` acknowledgement.
- The original vendor startup code supplies the sequence constants and delays.

Still unresolved for the UB320-i:

- Which GPIO bit connects to which physical reset, enable, mux or other signal.
- Electrical polarity and whether a high or low transition asserts a given function.
- Which exact edge in the device-index-zero sequence is the demodulator/tuner reset.
- Physical device identities behind encoded address bytes `0xEE` and `0xC0`, their electrical functions, and the exact relationship between their registers and board signals.
- GPIO pin-to-function mapping, electrical polarity and the physical meaning of each reset/enable transition.
- The complete device-level recovery policy outside the per-operation 10-attempt retry wrapper.
- Whether the PLEX and UB320-i boards share every GPIO electrical function (they must not be assumed to).

The independent implementation must not be used to import PLEX-specific GPIO roles such as satellite LNB control into the UB320-i.

## Linux implementation gate

The startup helper and its operation-level retry behavior are now statically reconstructed. A next code change may add isolated, DMA-safe transfer wrappers with mock coverage, but it must keep the startup sequence disabled until the UB320-i GPIO pin mapping, electrical behavior and complete device-level recovery policy are validated.

Do not add GPIO calls to the warm-device `.probe` path yet. Do not guess pin names, polarity, or use the old `0x90`/`0x91` prototype. No new USB command was sent for this note.

## References

- [UB320-i Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md), especially the `0x08` helper and GPIO startup sequence.
- [UB320-i protocol status](PROTOCOL-STATUS.md).
- [Startup helper and AVStream power callback reconstruction](STARTUP-HELPER-AND-POWER-CALLBACK-RECONSTRUCTION-2026-11-30.md).
- Independent ASV5211 implementation (different PLEX hardware): [GPIO builder](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/userland/src/write_protocol.cpp), [hardware validation](https://github.com/Khronos31/asicen-userland/blob/ed215c847979634245fb6a189c582831c462cf44/HARDWARE-VALIDATION.md).
