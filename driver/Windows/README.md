# Original KWorld UB320-i Windows driver package

The original package is retained here as static-analysis reference material:

- Archive: `Driver_UB320i_V1.09.10.26.091026.zip`
- Driver version/date: `1.09.10.26`, 2009-10-26
- Architectures: x86 and x64
- Cold loader device ID: `USB\VID_1738&PID_5211`
- Warm BDA device ID: `USB\VID_1B80&PID_B320`

The package contains `AS11Loader.sys` (cold-device PnP firmware loader) and `KWORLD_UB320i.sys` (warm-device BDA driver), together with INF and catalog files.

**Safety:** do not install or execute these vendor binaries as part of Linux bring-up. They are inspected offline only. The embedded firmware can be recovered and SHA-256-verified using `scripts/extract_firmware.py`; see [the static analysis](../../docs/WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md).

The archive is proprietary third-party material. Repository licensing does not grant additional rights to redistribute or modify the vendor binaries.
