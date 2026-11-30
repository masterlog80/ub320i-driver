# UB320-i startup helper and AVStream power callback reconstruction (2026-11-30)

## Scope and safety boundary

This note records static analysis of the original x64 KWORLD_UB320i.sys supplied in the conversation. The binary was disassembled offline; it was not executed. No USB command was sent to the tuner while producing this note.

Two call paths that were previously grouped together are now separated:

- 0x1A6C4 is a secondary normal-startup initialization helper. It performs two ordered groups of I2C-shaped vendor-IN writes for device index zero. The main startup routine has two call sites for it; the second is reached only if the first call fails.
- 0x13240 is the AVStream KSDEVICE SetPower callback. It handles Windows device-power transitions and issues conditional 0xFBxx GPIO masked updates. It is not a normal-startup helper and must not be inserted into Linux USB probe.

The physical identities behind the encoded address bytes and the electrical meaning of the GPIO bits remain unverified.

## Secondary startup helper at VA 0x1A6C4

The main initialization routine at VA 0x164DC calls the helper at VA 0x1A6C4 at two call sites, but the second call is conditional on failure of the first:

1. Read chip register 2 and select the device type. The captured response is 0x11 0x52 (type 0x11).
2. Run the mode-nonzero GPIO helper at VA 0x162C8: 0x0C00, wait 80 ms, then 0xF4F4, wait 100 ms.
3. For device type 0x11, run the device-index-dependent GPIO pulse sequence. For the captured device index zero: 0x10FF, wait 50 ms; 0x1000, wait 50 ms; 0x10FF, wait 50 ms.
4. Run the capability probe at VA 0x1A648. For index zero it uses bRequest=0x02, wValue=0x095A, wIndex=0, wLength=2 and retries up to ten times. A response whose leading status byte is not 0x01 is a protocol-level probe failure, even when the USB control transfer itself completes.
5. Call the secondary helper at VA 0x1A6C4 from VA 0x167C4. If it succeeds, the main routine skips the fallback GPIO block and continues to its later initialization path.
6. Only if the first helper call fails, run the fallback sequence: mode-zero GPIO (0x0400, wait 30 ms, then 0xF000); for device index zero, issue GPIO 0x0808; wait 200 ms; run mode-nonzero GPIO again (0x0C00, 80 ms, then 0xF4F4, 100 ms); then call the secondary helper again at VA 0x16812.
7. If the second helper call also fails, run mode zero again. The subsequent 0x0808 / 1-second branch depends on state bits at extension offset +0x619; Linux does not yet have a verified source for that Windows state byte.

The helper uses the device index at extension offset +0x674 and the associated device-state pointer at +0x678. The two programming groups below are executed on the index-zero path. The adjacent index-one path bypasses the groups; nonzero indices are not evidence that the same programming can be applied to another device instance.

### Group 1: writes to encoded address byte 0xEE

The helper at VA 0x1A9A8 writes the following register/value pairs in order. Each row is a separate bRequest=0x03 vendor-IN I2C-write-shaped operation:

| Order | Encoded address byte | Register | Data |
|---:|---:|---:|---:|
| 1 | 0xEE | 0x01 | 0x01 |
| 2 | 0xEE | 0x05 | 0x01 |
| 3 | 0xEE | 0x06 | 0x70 |
| 4 | 0xEE | 0x4D | 0x08 |
| 5 | 0xEE | 0xA1 | 0x40 |
| 6 | 0xEE | 0xA5 | 0x4C |
| 7 | 0xEE | 0xAC | 0x01 |
| 8 | 0xEE | 0xAD | 0x00 |
| 9 | 0xEE | 0xAE | 0x43 |
| 10 | 0xEE | 0xAF | 0x03 |
| 11 | 0xEE | 0xB9 | 0xD9 |
| 12 | 0xEE | 0xBD | 0xE9 |
| 13 | 0xEE | 0xC0 | 0x1C |
| 14 | 0xEE | 0xC4 | 0x20 |
| 15 | 0xEE | 0xC5 | 0x03 |
| 16 | 0xEE | 0x08 | 0x29 |
| 17 | 0xEE | 0x09 | 0x11 |
| 18 | 0xEE | 0x01 | 0x02 |
| 19 | 0xEE | 0x15 | 0x00 |

There is a 10 ms delay after the first write and another 10 ms delay after the eighteenth write (the second write to register 0x01). There is no evidence here to assign a component name or physical I2C address to 0xEE; retain it as the vendor's encoded address byte.

### Group 2: writes to encoded address byte 0xC0

After Group 1 succeeds, the helper at VA 0x1AD80 performs eight ordered writes:

| Order | Encoded address byte | Register | Data |
|---:|---:|---:|---:|
| 1 | 0xC0 | 0x00 | 0x10 |
| 2 | 0xC0 | 0x01 | 0xF1 |
| 3 | 0xC0 | 0x02 | 0xD8 |
| 4 | 0xC0 | 0x03 | 0x9D |
| 5 | 0xC0 | 0x04 | 0x09 |
| 6 | 0xC0 | 0x05 | 0x70 |
| 7 | 0xC0 | 0x06 | 0x67 |
| 8 | 0xC0 | 0x07 | 0xA0 |

Each write is made through the already reconstructed gate wrapper at VA 0x1A8E8: enable the gate-like setting by writing 0x01 to 0xEE:0x02 using bRequest=0x14 (write without STOP), write one register to encoded address byte 0xC0 using bRequest=0x03, then clear 0xEE:0x02 to 0x00 using bRequest=0x03. The observed transfer direction remains vendor IN; downstream write data is carried in setup wIndex, not a USB OUT data stage.

Do not label 0xC0 as a specific tuner or demodulator address without independent board-level evidence. The byte is preserved exactly as encoded by the KWorld helper.

### Retry and failure behavior

The shared operation wrapper at VA 0x1A5B8 calls the vendor control builder and retries an individual operation up to 10 attempts. After each unsuccessful attempt it waits 10 ms before retrying. Success is the helper's status result of 1.

The startup helpers abort their current ordered group when an operation still fails after the wrapper's retry limit. This is an operation-level retry policy; the disassembly does not show an automatic replay of the entire 19-write or 8-write group. The top-level helper returns a failure indication to its caller, which branches to its initialization failure path.

The two calls to 0x1A6C4 are separate invocations in the enclosing startup sequence. Do not collapse them into one call or omit the intervening GPIO phases.

## Correlation with the original 2026-11-29 USBPcap capture

The original capture has now been checked against both ordered programming groups and the preceding failed attempts. The two complete successful groups are real, but they were preceded by different retry histories. There were three helper invocations across two top-level initialization runs: one invocation aborted after exhausting retries; the other two completed.

| Top-level run / helper invocation | Submission interval (JST) | Result |
|---|---|---|
| Run A, helper call 1 | 17:54:07.028–17:54:07.277 | First EE:01=01 operation attempted 10 times; all responses begin 00, so the helper aborts before later registers |
| Run A, fallback GPIO | 17:54:07.298–17:54:07.617 | Mode-zero 0400/F000, GPIO 0808, 200 ms wait, then mode-nonzero 0C00/F4F4 |
| Run A, helper call 2 | 17:54:07.724–17:54:07.888 | EE:01=01 fails four times, succeeds on attempt five; remaining 18 EE writes and all eight gated C0 writes complete successfully |
| Run B, helper call 1 | 17:54:09.841–17:54:10.144 | EE:01=01 fails nine times, succeeds on attempt ten; remaining 18 EE writes and all eight gated C0 writes complete successfully |

For Run A, the successful 19-write EE sequence begins at 17:54:07.818 and ends at 17:54:07.865; its eight C0 writes follow at 17:54:07.866–17:54:07.888. For Run B, the successful EE sequence begins at 17:54:10.075 and ends at 17:54:10.123; its eight C0 writes follow at 17:54:10.123–17:54:10.144. The helper's first EE:01=01 transaction is included in each successful 19-write sequence, but in each case it succeeds only after the failed retry burst listed above.

The two top-level runs each made ten capability-probe attempts (0x02, wValue=0x095A, wIndex=0, wLength=2). Every completed USB control transfer returned response bytes 00 11; the USB transfer status itself was zero. This is a protocol-level capability mismatch because the Windows helper expects leading status 01, not a USB transport failure.

For the two startup blocks, the captured 0xC0 initialization values are identical: 0x10, 0xF1, 0xD8, 0x9D, 0x09, 0x70, 0x67 and 0xA0 for registers 0x00–0x07 respectively.

Across the full capture there are 22 successful 0x14 gate-open operations, 22 successful 0x03 gate-close operations (0xEE:0x02=0), and 22 successful writes to encoded address byte 0xC0. Six of those C0 writes are the later selector-5/6/7 channel-programming writes for two channel selections; the remaining 16 are the two eight-register startup groups above. This links the reconstructed gate wrapper to both startup and later channel selection.

The capture also contains one bRequest=0x08 request with wValue=0xFB07 at 17:53:31.908 JST; the one-byte completion is 0x07. This confirms that the power-callback GPIO command was exercised in the recorded session. The USB capture alone does not identify the exact Windows power transition or assign a physical pin function to the value.

These observations upgrade the two startup programming groups from static-only findings to sequences directly corroborated by the original hardware capture. The trace also confirms the first helper call can fail and trigger the GPIO recovery block, while the second helper call can complete after retries. The capture does not identify the physical components behind encoded address bytes 0xEE and 0xC0 or the electrical roles/polarities of the GPIO pins.

## The 0xFBxx operation belongs to Windows device power management

### Dispatch-table registration

The driver passes a KS device descriptor to KsInitializeDriver. Its KSDEVICE_DISPATCH table begins at VA 0x24A90; the SetPower member is at byte offset 0x60 (the thirteenth function-pointer slot) and contains VA 0x13240.

Microsoft's [KSDEVICE_DISPATCH documentation](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ks/ns-ks-_ksdevice_dispatch) defines the SetPower callback member, and Microsoft's [PFNKSDEVICESETPOWER callback documentation](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ks/nc-ks-pfnksdevicesetpower) documents its Device, Irp, To and From parameters. The x64 function at VA 0x13240 uses the matching argument positions: RCX=Device, RDX=Irp, R8D=To, and R9D=From. This identifies it as the AVStream SetPower callback, not a normal-startup routine.

Windows defines PowerDeviceD0 as numeric state 1. The callback compares To with 1 to choose the D0 path; all other target device-power states take the non-D0 path. See Microsoft's [DEVICE_POWER_STATE enumeration](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ne-wdm-_device_power_state).

### Recovered bRequest=0x08 masked updates

The callback first reads register 2 using bRequest=0x17. Only the exact successful response 16 52 selects type 0x16; otherwise the callback uses the type-0x11 default. It then conditionally calls the existing vendor-IN GPIO helper (bRequest=0x08, wIndex=0, wLength=1, raw one-byte reply).

The recovered masked-update values are:

| Target state / condition | Type 0x11 | Type 0x16 |
|---|---:|---:|
| To != PowerDeviceD0 | 0xFB0F | 0xFB8F |
| To == PowerDeviceD0, required state bits absent | 0xFB07 | 0xFB07 |
| To == PowerDeviceD0, state bits present and both gate-state bytes are zero | 0xFB0F | 0xFB07 |
| To == PowerDeviceD0, state bits present but either gate-state byte is nonzero | no GPIO operation | no GPIO operation |

For the D0-specific conditions, the callback tests both bits 0x02 and 0x10 in the device-state byte at extension offset +0x619. It then checks extension bytes +0x72C and +0x72D. When both bits are set and both bytes are zero, it uses the chip-dependent row in the table. If either bit is absent, it uses the fallback 0xFB07. If both bits are set but either byte is nonzero, it skips the GPIO operation and continues through its event/flag handling.

These values decode as mask 0xFB and value 0x0F, 0x8F or 0x07 under the cross-model ASV5211 0x08 convention (wValue=(mask << 8) | value). The mask/value encoding is corroborated; the physical pin function, polarity and electrical effect on the UB320-i are not.

### Additional D0 power-IRP follow-up

In the special D0 branch (both state bits set, both gate-state bytes zero), after the GPIO operation the callback checks a state flag at extension offset +0x750 and compares From against D0. When the flag is clear and From != D0, it invokes the internal helper at VA 0x10D20.

That helper clears two kernel events, then calls PoRequestPowerIrp for IRP_MN_SET_POWER with numeric device power state 3 (PowerDeviceD2), completion routine VA 0x10CFC, and the device extension as context. It also updates internal power-state bookkeeping. This is Windows power-management coordination; it is not evidence of a USB reset, tuner initialization or a startup delay.

## Linux implementation implications

- Keep 0x1A6C4's startup writes and 0x13240's SetPower callback as two distinct state machines.
- Do not call the 0xFBxx callback sequence from the warm-device USB probe.
- Do not copy Windows PoRequestPowerIrp behavior directly into Linux. A Linux runtime/system-PM implementation will need its own lifecycle mapping and state serialization.
- The startup helper's encoded 0xEE and 0xC0 sequences are now statically reconstructed, but physical device identity, on-board electrical behavior and the full relationship to GPIO pin functions remain unverified.
- No Linux operational command is enabled by this documentation change. Keep GPIO, initialization, I2C, tuning, stream and DVB registration disabled until a staged implementation has mock coverage and the required hardware validation.

## Evidence locations

The following x64 addresses are the principal disassembly anchors:

| Address | Recovered role |
|---:|---|
| 0x164DC | Main startup/type initialization routine |
| 0x1678B | Capability probe call |
| 0x167C4, 0x16812 | Two calls to secondary helper |
| 0x1A6C4 | Secondary startup helper |
| 0x1A9A8 | First initialization group to encoded address byte 0xEE |
| 0x1AD80 | Second initialization group to encoded address byte 0xC0 |
| 0x1A5B8 | Per-operation retry wrapper (10 attempts, 10 ms interval) |
| 0x1A8E8 | Gate-wrapped write to encoded address byte 0xC0 |
| 0x24A90 | KSDEVICE_DISPATCH table |
| 0x13240 | SetPower callback with conditional 0xFBxx masked updates |
| 0x10D20 | Internal follow-up D2 power-IRP helper |

These are static-analysis findings from the supplied x64 binary. The USBPcap session remains the source for observed wire transactions; a disassembly call path alone does not prove that every conditional branch was exercised by the captured hardware session.
