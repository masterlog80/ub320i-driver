# Ubuntu 24.04 host inventory — 2026-11-29

## Summary

The user's Ubuntu 24.04.5 LTS VM has the required generic Linux DVB foundations and sees the UB320-i bootloader device through USB passthrough. The device is currently in its cold/bootloader state; no firmware was uploaded during this inventory.

## Host

- Distribution: Ubuntu 24.04.5 LTS (Noble Numbat)
- Architecture: x86_64
- Kernel: 6.8.0-151-generic
- Matching kernel headers: installed at `/usr/src/linux-headers-6.8.0-151-generic`, with `/lib/modules/6.8.0-151-generic/build` symlink.

## DVB support

The running kernel reports:

| Configuration | Value | Interpretation |
|---|---:|---|
| `CONFIG_MEDIA_SUPPORT` | `m` | Media framework is modular |
| `CONFIG_MEDIA_USB_SUPPORT` | `y` | USB media support is built in |
| `CONFIG_DVB_CORE` | `m` | DVB core is modular |
| `CONFIG_DVB_USB` | `m` | Legacy DVB-USB framework is modular |
| `CONFIG_DVB_USB_V2` | `m` | DVB-USB v2 framework is modular |
| `CONFIG_RC_CORE` | `m` | Remote-control core is modular |

The corresponding `dvb-core`, `dvb_usb` and `dvb_usb_v2` modules are installed and `modinfo` reports a vermagic matching the running kernel. Multiple DVB-USB v2 device drivers are also installed.

No DVB/media modules were loaded at the time of the inventory. This is not an error: the inventory was deliberately passive.

## USB passthrough and device state

The VM sees:

- USB ID: `1738:5211`
- Manufacturer string: `ASICEN`
- Product string: `AUSBDTV`
- USB speed: high-speed (480 Mbit/s)
- Sysfs device path: `2-1`
- USB interface driver: none

This confirms that the physical tuner is passed through to the Ubuntu guest and enumerates in its cold/bootloader identity. It has not yet re-enumerated as warm ID `1b80:b320`.

The kernel log records the initial connection and a later disconnect/reconnect, with the device returning as `1738:5211`. No firmware upload was performed by the inventory.

## DVB device nodes

Neither `/sys/class/dvb` nor `/dev/dvb` exists yet. This is expected before a compatible device-specific driver registers a DVB adapter. The generic DVB-USB frameworks do not automatically support every USB tuner.

## Inventory command caveat

The VM's `lsusb` implementation rejected the `-nn` option used by the first version of the inventory script. This did not prevent identification: the sysfs USB IDs and kernel log independently confirmed `1738:5211`. The script should use plain `lsusb` for compatibility.

## Conclusion and next safe step

The Ubuntu VM is suitable for subsequent development:

- DVB core and both DVB-USB frameworks are available.
- Matching kernel headers/build tree are installed.
- USB passthrough works and the cold device is visible.

At the time of this inventory, the next planned action was a **read-only USB descriptor probe** using the repository's `ub320i_probe.py` and PyUSB. That was a planning note for the 2026-11-29 snapshot, not the current implementation direction.

The project has since moved to a kernel-driver-first sequence. The verified cold-device firmware-loader implementation is tracked separately in draft PR #8; it must be compiled against this VM's exact `6.8.0-151-generic` headers and reviewed before a deliberate firmware-upload test. No successful Linux firmware upload is claimed by this inventory. The old `0x90`/`0x91` operational prototype remains disabled.
