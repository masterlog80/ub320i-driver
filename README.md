# KWorld UB320-i (ASV5211) USB research

> **Status: experimental research only. This repository does not currently provide a working tuner, DVB frontend, or MPEG-TS capture path. Do not use it to tune or stream the device.**

The project targets the KWorld UB320-i Japanese ISDB-T ONE SEG USB tuner. The current direction is **userspace USB control**, not a Linux DVB kernel module. The operational protocol is only partially documented, and the transport-stream path remains unsolved.

## What this repository currently provides

| Component | Purpose | Hardware impact |
|---|---|---|
| `load_firmware.py` | Explicit upload of the 16 KiB boot image to a cold `1738:5211` device | Writes firmware and causes re-enumeration; use only when deliberately testing firmware load |
| `ub320i_probe.py` | Print USB device/configuration/interface/endpoint descriptors | Read-only; does not claim an interface or send vendor requests |
| `firmware/ub320i.fw` | Firmware image used by the loader | Image identity has not been verified byte-for-byte against the vendor image |
| `rules/99-ub320i.rules` | Optional USB-device permissions | Changes local udev permissions only |

The earlier Python tuner and protocol explorer have been removed because they used unverified register requests and allowed arbitrary writes. The earlier DVB-USB kernel-module prototype and build helper have also been removed; they were based on the same incorrect operational assumptions and are not usable on the target Armbian kernel described below.

## Hardware identity

| Property | Value |
|---|---|
| Product | KWorld UB320-i |
| Bridge chipset | AsicEn ASV5211 |
| Reception standard | Japanese ISDB-T ONE SEG |
| Cold / bootloader USB ID | `1738:5211` |
| Warm / firmware-loaded USB ID | `1b80:b320` |
| Japanese UHF channel plan | Channels 13–52, 6 MHz raster |

The USB IDs were identified from the vendor driver package. Channel-frequency arithmetic alone is not a tuner implementation: the actual tuning operation is performed through the demodulator/tuner I²C path.

## Current hardware protocol findings

The following command families are based on the latest hardware observations supplied during the UB320-i investigation. They are **not yet a complete protocol specification**. In particular, this repository does not yet encode their request direction, exact setup-packet fields, payload formats, response lengths, ordering, or error/retry behavior.

| Request | Observed role |
|---|---|
| `0x17` | Register read |
| `0x03`, `0x02` | I²C operations |
| `0x08` | I/O pin operations |
| `0x04`, `0x05` | Bridge-register operations |
| `0x06`, `0x07` | Start and stop a pipe |

There are additional requests that still need to be catalogued. Do not infer transfer parameters from the request number alone, and do not send guessed commands.

### Tuning

Tuning is not a 32-bit frequency write to a bridge register. The observed path uses **three tuner I²C writes through the demodulator's I²C gate**, with tuner values selected from a **56-entry table** in the reference driver.

The actual table contents and the complete transaction details are not yet recorded in this repository. Until the table, tuner address, gate-open/gate-close sequence, and all three payloads are transcribed and checked, no tuning command is implemented here.

### Startup and device identification

Startup requires a hardware reset pulse, timing delays, retries, and a chip-ID read. The previous prototype's writes labelled “reset” were sent through an invented register protocol; they are not a substitute for the observed hardware sequence.

The precise reset line/polarity, pulse width, delay values, retry conditions/count, chip-ID register, and expected ID value must be captured in the protocol notes before implementation. This repository deliberately does not guess them.

### USB bulk endpoints and pipes

The warm device exposes **two bulk IN endpoints**. Endpoint `0x82` is **not** established as a status endpoint. The observed bridge pipe mechanism delivers data for a selected PID; pipe start/stop is controlled separately.

The passive probe reports endpoint addresses and transfer types from descriptors but does not assign semantic roles to endpoints. The current code does not start a pipe or read either endpoint. A valid transport stream has not yet been captured.

## Why there is no kernel module

The retired C prototype depended on the Linux **DVB-USB v2** and DVB frontend frameworks, while the target Armbian kernel used in this project (`5.4.125-legacy-sunxi64`) has no TV/DVB support enabled. Adding an out-of-tree source file or copying the internal DVB-USB header cannot supply missing kernel frameworks or exported symbols.

A kernel driver is not the next step. First establish correct userspace initialization, tuning, lock detection, pipe setup, and a valid TS capture. A kernel integration can be reconsidered only after those operations work and the target kernel provides the required DVB framework.

## Firmware upload

The cold device is identified as `1738:5211`; after firmware upload it is expected to re-enumerate as `1b80:b320`.

The loader currently uses the following transfer plan, derived from static analysis of the KWorld loader:

| Segment | Request | Offset (`wValue`) | Length | `wIndex` |
|---:|---:|---:|---:|---:|
| 1 | `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| 2 | `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| 3 | `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| 4 | `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

This describes the loader transfer layout, not the identity or correctness of the checked-in firmware bytes. The image has not been compared byte-for-byte with a vendor-extracted UB320-i image. A warm USB ID after upload confirms re-enumeration only; it does not confirm successful tuner initialization or reception.

To inspect the transfer plan without writing anything:

~~~bash
python3 load_firmware.py firmware/ub320i.fw --dry-run
~~~

A real firmware upload is explicit and writes the device:

~~~bash
sudo python3 load_firmware.py firmware/ub320i.fw
~~~

Do not run the upload merely as a way to test the operational protocol.

## Read-only USB descriptor probe

Install PyUSB:

~~~bash
python3 -m pip install pyusb
~~~

Run the passive probe after the device has enumerated:

~~~bash
python3 ub320i_probe.py
~~~

It lists the cold/warm USB IDs, configurations, interfaces, alternate settings, and endpoint addresses/types. It does not:

- detach a kernel driver;
- claim or release an interface;
- send vendor control requests;
- write registers, GPIOs, I²C data, or firmware;
- start/stop a pipe; or
- read endpoint data.

To save its output as JSON:

~~~bash
python3 ub320i_probe.py --json
~~~

Optional udev permissions can be installed with:

~~~bash
sudo make install-rules
~~~

The rule only grants access to the two USB IDs; it does not create DVB nodes.

## What is still needed before a tuner implementation

The next implementation must be driven by a reproducible hardware trace or a fully transcribed, source-backed reference sequence. At minimum, record:

1. **Reset/startup:** GPIO or bridge request, direction, value/mask, polarity, pulse width, delays, retry policy, chip-ID request/register, and expected bytes.
2. **I²C gate:** demodulator address, gate enable/disable sequence, transfer direction, repeated-start/stop behavior, and status handling.
3. **Tuner programming:** tuner address and all three writes for each entry in the 56-entry table, including the frequency/channel mapping.
4. **Demodulator programming:** register writes required before and after tuner programming, including lock/status reads.
5. **Pipe setup:** exact pipe number, PID selection, request parameters for start/stop, required ordering, and which bulk IN endpoint carries each pipe.
6. **Stream validation:** a raw capture showing sustained data, 188-byte packet alignment if applicable, valid sync bytes, and valid MPEG-TS tables.

Do not treat mock tests, a successful firmware upload, descriptor enumeration, or a responding control request as proof of a working stream.

## Current verification matrix

| Area | Status |
|---|---|
| Cold and warm USB IDs | Identified from vendor package; reconfirm with the probe on the target |
| Firmware transfer layout | Static-analysis findings recorded; live success is a separate check |
| Firmware image identity | **Unverified** |
| Operational control request families | Hardware observations recorded; full setup-packet details incomplete |
| Reset/retry/chip-ID sequence | Known to be required; exact values not yet transcribed |
| Tuner I²C sequence and 56-entry table | Known in principle; data not yet recorded in this repository |
| Endpoint descriptors | Passive probe available; endpoint roles are intentionally not hard-coded |
| Pipe/PID setup | Not implemented |
| Channel lock/status | Not implemented |
| MPEG-TS capture | **Not solved / not verified** |
| Kernel DVB support on target | Not available in the previously used Armbian 5.4.125 target |

## Repository layout

~~~text
ub320i-driver/
├── README.md
├── LICENSE
├── Makefile
├── firmware/
│   └── ub320i.fw
├── load_firmware.py
├── ub320i_probe.py
└── rules/
    └── 99-ub320i.rules
~~~

## Licensing

- Python tools and repository support files are covered by the repository license.
- The firmware image is third-party material; the repository license does not grant rights to redistribute it.
- Vendor Windows driver binaries are not included.
