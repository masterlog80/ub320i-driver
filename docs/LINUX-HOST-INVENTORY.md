# Linux host inventory and first UB320-i checks

## Purpose

Collect a read-only snapshot of the Linux host before attempting to load firmware or communicate with the UB320-i. The first target is the Ubuntu 24 VM.

The inventory distinguishes three separate capabilities:

1. DVB core (CONFIG_DVB_CORE): generic Linux DVB framework.
2. DVB-USB framework (CONFIG_DVB_USB / CONFIG_DVB_USB_V2): framework used by many USB tuners.
3. A device-specific driver: code that knows the UB320-i / ASV5211 protocol.

Having the first two does not mean that a UB320-i driver exists. At the time of this inventory no device-specific driver had been tested on this host. The current kernel-driver-first effort starts with a separately developed cold-device firmware-loader module (draft PR #8); that stage is not a complete DVB receiver.

## Run the inventory script

From the repository root:

~~~bash
chmod +x scripts/ubuntu-dvb-check.sh
./scripts/ubuntu-dvb-check.sh | tee ubuntu-dvb-inventory.txt
~~~

The script is read-only. It does not load or unload kernel modules, claim or detach USB interfaces, upload firmware, or send vendor control/bulk transfers. It prints the running kernel, Ubuntu release, relevant kernel config options, installed module files, module metadata, header availability, USB enumeration, DVB device nodes and relevant kernel messages.

Please share the resulting ubuntu-dvb-inventory.txt. Review hostnames and other environment details before posting publicly.

## Expected UB320-i identifiers

The device is expected to appear in one of two states:

| State | USB ID | Meaning |
|---|---|---|
| Cold / bootloader | 1738:5211 | Firmware may need to be loaded |
| Warm / firmware-loaded | 1b80:b320 | Operational firmware has enumerated |

The Windows capture confirmed the warm ID after firmware upload. The cold ID is supported by vendor INF/configuration evidence, but was not independently visible in that capture.

If neither ID appears, first check VM USB passthrough and host ownership. Do not attempt protocol commands until the guest sees the device.

## How to interpret the result

- CONFIG_DVB_CORE=y or m: DVB core is built in or modular.
- CONFIG_DVB_USB_V2=y or m: DVB-USB v2 support is configured.
- A dvb_usb_v2 module file or successful modinfo dvb_usb_v2: module metadata is installed for this kernel.
- /lib/modules/$(uname -r)/build: kernel headers/build tree are available through the conventional path.
- /dev/dvb/adapterN/: a DVB adapter has registered. This alone does not prove that the tuner is supported or receives a valid stream.
- No /dev/dvb node is expected until a compatible device driver registers an adapter.

A module can be configured as built-in and therefore have no separate .ko file. Conversely, a module file may exist but fail to load due to missing dependencies, version mismatch or kernel configuration.

## Next step after inventory

Review the output before making changes. This inventory confirmed that Ubuntu 24.04.5 has the DVB core, DVB-USB v2 framework and matching build headers needed for native kernel development. The current direction is kernel-driver-first: compile and review the cold-device firmware-loader stage, then perform a deliberate firmware-load test before implementing warm-device operations. The old archived `0x90`/`0x91` interface remains disabled.

The successful Windows live-preview capture remains our protocol reference. In particular, the raw endpoint 0x81 data did not show ordinary 188-byte MPEG-TS sync, even though the official KWorld application displayed live moving video. We must therefore understand the Windows data-path framing/processing rather than assume that the tuner failed to lock.
