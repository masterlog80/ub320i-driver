# UB320-i read-only diagnostics: physical hardware validation (2026-12-01)

## Environment

- Host: Ubuntu 24.04.5 LTS, x86_64
- Kernel: `6.8.0-151-generic`
- Device: physical KWorld UB320-i / AsicEN ASV5211
- Driver: `ub320i_fw`, built from the repository's `main` after fast-forwarding to commit `b0aa5661229dc961bc4486cb4784e2b2781db8e2`
- Module parameters: `readonly_config_probe=1 readonly_capability_probe=1`
- `enable_startup` remained disabled

## Build and host tests

The user ran:

```sh
git pull --ff-only origin main
make kernel W=1
make test
sudo make install
```

Results:

- Kernel module build completed successfully with `W=1`.
- All 27 C test executables passed.
- The USBPcap extraction/framing test passed: 866 completions, 3,545,088 bytes, 18,856 candidate records, one duplicate tail block and 144 trailing bytes.
- All 5 Python MPEG-TS tests passed.
- Installation copied `ub320i_fw.ko` and `firmware/ub320i.fw`, then ran `depmod -a`.

The compiler warning reported different executable names (`x86_64-linux-gnu-gcc-13` versus `gcc-13`) but the same GCC 13.3.0 version/build. BTF generation was skipped because the matching `vmlinux` was unavailable; neither prevented the build or installation.

## Physical cold-to-warm sequence

After disconnect/reconnect, the kernel log showed:

1. Cold bootloader enumerated as USB ID `1738:5211`.
2. The driver detected the UB320-i cold bootloader.
3. Four firmware segments completed, totaling 10,240 bytes.
4. The cold device disconnected and re-enumerated as warm USB ID `1b80:b320`.
5. The warm probe reported register-2 status `01`, ID `1152`, and ASV5211 device type `0x11`.

This confirms the firmware upload and cold-to-warm USB re-enumeration on this host/kernel combination.

## Read-only EEPROM identity diagnostic

The opt-in `readonly_config_probe=1` diagnostic completed successfully:

```text
read-only EEPROM identity validated (magic and warm VID/PID match)
```

The diagnostic validates the status, EEPROM magic and warm VID/PID match. It does not print the EEPROM payload or derived device-information bytes.

## Read-only capability diagnostic

The opt-in `readonly_capability_probe=1` diagnostic completed ten USB control-IN attempts and received complete two-byte responses:

```text
read-only capability probe: unsupported status=00 value=11 attempts=10 (complete USB responses)
```

This is a protocol-level unsupported result, not a USB transport failure. It matches the `00 11` response observed in the Windows USB capture. It does not establish that the capability is available or that startup should proceed.

## Safety boundary and remaining work

Both diagnostics are read-only. The test did not enable `enable_startup` and did not send GPIO updates, I²C writes, tuner commands, bridge/filter writes, stream start/stop requests or bulk reads. It did not test tuner initialization, channel lock, decryption, MPEG-TS output or TV reception.

**Do not enable `enable_startup` based on this result.** The next hardware milestone still requires a separately reviewed and justified startup sequence, with GPIO pin roles/polarity and the secondary helper's hardware effects understood before any write is attempted. A successful firmware upload and read-only identity checks are not proof of receiver operation.

## Result

The physical device has now validated:

- cold bootloader detection;
- firmware upload and warm re-enumeration;
- ASV5211 type-0x11 identification;
- read-only EEPROM identity validation; and
- read-only capability-query transport and its protocol-level unsupported response.

No tuner, channel-lock, streaming or reception functionality is claimed by this test.
