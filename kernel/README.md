# UB320-i Linux USB/DVB driver bring-up

This directory contains the early native Linux kernel component for the KWorld
UB320-i (AsicEN ASV5211). It performs the verified cold-boot firmware upload
and a read-only register-2 identification on the warm device. A reconstructed
GPIO/capability/secondary-helper startup segment is available only through the
explicit, disabled-by-default `enable_startup` module parameter. It is
An experimental DVB frontend/demux path is available only through the
separate, disabled-by-default `enable_dvb` module parameter and a privileged
manual sysfs registration command after startup and session preparation.
Normal USB binding does not register DVB nodes, and physical reception is not
yet validated.

## Scope

The module matches the cold bootloader USB ID `1738:5211` and the warm
firmware-loaded ID `1b80:b320`. On the cold device, probe allocates a dedicated unbound workqueue, queues the firmware job
and returns promptly. That worker requests `ub320i.fw` and sends the
four confirmed vendor control-OUT transfers on that isolated workqueue. The per-interface worker
context holds a USB-device reference; disconnect synchronously cancels or
drains the job before releasing that reference and the devm-managed context.
Firmware loading/upload errors are reported asynchronously in the kernel
log because probe has already returned success. The cold interface exposes a
read-only `firmware_status` attribute with state, errno and attempt count, plus
a privileged `firmware_retry` attribute accepting `retry` after a failed
upload. It refuses concurrent retries and retries after success. This allows
recovery from transient firmware-loading/USB errors without unplugging the
receiver; all attempts remain on the dedicated workqueue.

On the warm device, the default behavior is one read-only register-2
identification request (`bRequest=0x17`, vendor IN, `wValue=0x0002`,
`wIndex=0`, `wLength=3`) with the status byte and two returned ID bytes logged.
The helper `scripts/provision_ap_key.sh` provisions a 16-byte raw AP-key
file as a kernel `logon` key named `ub320i:ap-key`. It passes the file on
stdin to `keyctl padd`, never puts the bytes in process arguments, and
suppresses the returned key serial. Run it and the sysfs writes from the same
root login shell so the sysfs store searches that shell's session keyring:

```sh
sudo -i
/path/to/ub320i-driver/scripts/provision_ap_key.sh /secure/path/ap-key.bin
# Locate the warm interface's sysfs files.
find /sys/bus/usb/devices -maxdepth 2 \( -name ap_key -o -name state -o -name session -o -name dvb \)
printf 'load\n' > /sys/bus/usb/devices/DEVICE/ap_key
cat /sys/bus/usb/devices/DEVICE/state
printf 'prepare\n' > /sys/bus/usb/devices/DEVICE/session
cat /sys/bus/usb/devices/DEVICE/state
```

Replace `DEVICE` with the matching USB interface directory. The EEPROM read is enabled by default; it can be disabled at module load with
`readonly_config_probe=0`. Session preparation requires the validated config. Keep the key file protected and remove
temporary copies when no longer needed. The helper does not print or transmit
the key itself.

The warm interface exposes a read-only `state` attribute and a write-only
`ap_key` attribute. `ap_key` accepts `load` to retain the `ub320i:ap-key`
logon-key reference from the writing process's keyrings, or `clear` to release
it. `state` reports the device type, chip-ID and EEPROM probe errno values,
configuration-cache readiness, and AP-key/session readiness; it never exposes
key or EEPROM bytes. A zero status means success; negative values are Linux
errno codes, including `-EOPNOTSUPP` when the optional EEPROM read is disabled. EEPROM configuration is cached only when
`readonly_config_probe=1` validates the identity, and is wiped on disconnect.
`session` accepts `prepare` to derive a fresh CSPRNG-backed type-0x11 session
from the cached configuration and retained AP-key reference, or `clear` to
wipe it. This is software-only preparation: it does not send request `0x13`,
register DVB nodes, or start tuner/stream operations. The generated session
strategy remains unvalidated against the physical receiver.

The separate `enable_startup=1` module parameter opts into the reconstructed
GPIO/capability/secondary-helper segment after successful identification.

## Experimental DVB registration (manual, disabled by default)

To expose the DVB frontend/demux nodes for controlled testing, the module must
be loaded with **both** `enable_startup=1` and `enable_dvb=1`. These parameters
are read-only after module load. `enable_startup=1` sends the reconstructed
GPIO/I2C startup sequence on the warm-device worker; do not enable it on a
receiver in service or outside a controlled test.

After startup completes and the AP key has been provisioned and the software
session prepared, register the adapter explicitly:

```sh
# Load-time options (configure through your normal modprobe setup).
# The module parameters default to false.
cat /sys/bus/usb/devices/DEVICE/state
printf 'register\n' > /sys/bus/usb/devices/DEVICE/dvb_control
```

The `dvb_control` attribute accepts `register` and `unregister`. It is
deliberately not named `dvb`: the DVB core creates a `dvb/` class directory
under the interface for its device nodes, and a file with that name makes
registration fail with `-EEXIST`. Registration itself
only creates the DVB adapter, frontend and demux nodes; it does not start USB
streaming. A frontend tune request writes the tuner frequency. The first demux
feed then invokes the managed stream lifecycle: filter preparation, optional
request `0x12` when the capability probe failed, the session-derived 20
request-`0x13` writes, host bulk reader, channel start request `0x06`, and
filter-run enable. The last feed stops the channel and
reader. USB disconnect has a separate teardown path that quiesces host URBs
without trying to send a stop command to a vanished device.

**Important limitations:** this is an experimental integration point, not a
claim of reception. Request `0x12` is placed between filter preparation and
request `0x13` based on the reconstructed type-0x11 path; the returned byte
remains opaque and this ordering still needs physical validation. The
PID-table writer and hardware wildcard/empty-table semantics are also not
validated.
The CSPRNG-generated session has not been accepted by the physical receiver,
and no decrypted hardware MPEG-TS stream has been validated. Keep
`enable_dvb=0` for normal use; do not use the experimental path for recording
or production reception until these blockers are resolved and the staged
hardware test passes.

| Request | Firmware offset (`wValue`) | Length | `wIndex` |
|---|---:|---:|---:|
| `0xAB` | `0x0000` | `0x0C00` | `0x55DC` |
| `0xAB` | `0x2000` | `0x0400` | `0x55DC` |
| `0xAB` | `0x2800` | `0x1000` | `0x55DC` |
| `0xAC` | `0x3800` | `0x0800` | `0x55DC` |

The image must be exactly 16 KiB. Only 10 KiB are sent; the non-contiguous
offsets are intentional and match the vendor loader and the successful
2026-11-29 capture. Each transfer is checked for a complete byte count.

By default, the warm probe sends the captured read-only `0x17` register-2
request and validates the EEPROM identity with read-only request `0x0C`.
The latter caches the 58-byte configuration in kernel memory only after the
magic and warm VID/PID checks pass; temporary and cached configuration are
wiped on disconnect. Disable it with `readonly_config_probe=0` if desired.
The probe recognizes the observed device-type responses `11 52` and `16 52`;
any other two-byte response is rejected. GPIO/I2C startup operations run only
when the module is loaded with `enable_startup=1`.
The default is `false`, and the module parameter is read-only after load.
The opt-in path is still mock-only; it has not been tested against physical
hardware. The module does not yet issue bridge/pipe initialization, tuning
requests, bulk reads, packet decryption or DVB registration.

To inspect the parameter compiled into a local module without loading it:

```bash
modinfo -p kernel/ub320i_fw.ko
```

The output should include `enable_startup:`. This checks the **file on disk**,
not the currently loaded module. If `insmod` reports `File exists`, an
instance is already loaded; rebuilding the `.ko` does not replace it. Do not
unload a module while the tuner is in active use. After a deliberate,
controlled unload/reload, inspect the live parameter with:

```bash
cat /sys/module/ub320i_fw/parameters/enable_startup
```

It should read `N` by default. Keep the parameter disabled; do not enable
startup until the outstanding GPIO/tuner and stream behavior has been
validated on hardware.

## Hardware validation record

On 2026-12-01, the latest source revision was built with `W=1`, installed
on Ubuntu 24.04.5 LTS x86_64 running kernel `6.8.0-151-generic`, and tested
with the physical tuner. The freshly built and installed module reported the
same `srcversion` (`34C23163BD826459D987FAE`). With
`enable_startup=N`, a physical disconnect/reconnect produced this sequence:

1. Cold bootloader enumerated as `1738:5211`.
2. The driver completed four firmware transfers totaling 10,240 bytes.
3. The cold USB interface disconnected.
4. The device re-enumerated as `1b80:b320` on the same USB bus.
5. The warm probe read register `0x02` and reported status `01`, ID
   `11 52` (ASV5211 type `0x11`).
6. The passive observer independently reported PASS for the cold-to-warm
   transition.
7. With `readonly_config_probe=1`, the read-only `0x0C` EEPROM
   diagnostic validated the response status, magic and warm VID/PID. It did
   not log the EEPROM payload or derived identity bytes.
8. With `readonly_capability_probe=1`, the vendor-IN `0x02` capability
   diagnostic returned `status=00 value=11` on all ten attempts, with
   complete USB responses. This matches the Windows capture and confirms
   that the capability is reported unsupported; it is not a USB transport
   failure.

The installed firmware was 16,384 bytes with SHA-256
`46d0b61554f436516445a8afbc7114de434cc7d13a8bc964cb870d68c090967`.
These checks validate firmware loading, USB re-enumeration, read-only chip
identification, EEPROM identity and the captured unsupported-capability
result on this host/kernel combination. They do **not** validate GPIO
startup, tuner/demodulator initialization, channel lock, bulk streaming,
decryption, MPEG-TS validity or TV reception. The `enable_startup`
parameter was kept disabled throughout.

A follow-up physical reconnect after the asynchronous-workqueue change
confirmed that the cold probe schedules firmware upload, all four firmware
segments complete, and the device re-enumerates as `1b80:b320`. Warm
chip identification and both read-only diagnostics also completed with the
expected results. The supplied reconnect log contained no
`workqueue: hub_event hogged CPU for >13333us` warning. This is positive
hardware evidence that moving firmware I/O out of the hub-event callback
addressed the earlier delay on this host; it is not a guarantee for every
kernel or host controller. Startup remained disabled, and no tuner or stream
operations were attempted.

## Protocol request builders and host tests

The shared pure builder in `ub320i_protocol.h` describes vendor-IN setup
fields without performing USB I/O. The active chip-ID probe uses its `0x17` register-read builder. The
`enable_startup=1` path additionally uses the shared builders for the captured
`0x02` capability read, `0x08` GPIO masked update, and reconstructed `0x03`
/ `0x14` I2C-write-shaped requests. With the default parameter value, none of
those operational requests is sent.

Run the host-side serialization tests from the repository root:

```bash
make -C tests clean test
```

The tests compare all eight USB setup bytes, including little-endian
`wValue`, `wIndex` and `wLength`. They also exercise raw GPIO readback,
status-prefixed I2C responses, the retry limit, and the open/write/close
sequence (including gate closure after a target-write failure). They do not
open USB devices or send commands.

## Operational transport helpers

The module now also contains an injected-I/O transport layer for the captured
GPIO and I2C request families. Its USB adapter uses a kmalloc-backed bounce
buffer for every control-IN response; the mock layer can run without USB.

- GPIO `0x08` performs one masked update and returns the one-byte value as raw
  readback. It does not interpret that byte as status `0x01`.
- I2C writes `0x03` and write-without-STOP `0x14` require a complete,
  status-prefixed response beginning with `0x01`. Each individual request
  retries up to 10 times with 10 ms gaps.
- The gated write helper performs `0x14` gate-open, one `0x03` target write,
  then `0x03` gate-close. Once gate-open succeeds it attempts gate-close even
  when the target write fails.

The warm probe remains read-only unless `enable_startup=1` was supplied when
the module was loaded. The transport layer is mockable, but no tuner lock,
streaming or DVB functionality is implemented.

## Bridge, filter and stream-control helpers (offline only)

The pure and injected-I/O helpers in `ub320i_bridge.h` reconstruct the
captured request fields for bridge register read/write (`0x04`/`0x05`),
channel-filter reset (`0x09`), and stream-channel start/stop
(`0x06`/`0x07`). The helpers are included by the kernel module so the
kernel compiler checks their types, but **the warm-device probe does not call
them**. The same header also exposes the exact one-byte zero-setup request
shapes for opaque requests `0x0A` and `0x12`.

- `0x04`: register selector in the low byte of `wValue`; response is status
  `0x01` followed by register data.
- `0x05`: first data byte in the high byte of `wValue`; subsequent bytes
  are packed into `wIndex`, low byte first. Writes are limited to the
  captured helper's one-to-three-byte range.
- `0x09`: channel in the low byte and mode in the high byte of `wValue`.
- `0x06`/`0x07`: channel in `wValue`, with the one-byte `0x01` response
  observed in the capture.
- `0x0A`/`0x12`: zero `wValue`/`wIndex`, one-byte response. The new
  `ub320i_transport_opaque_query()` returns that byte unchanged; it does not
  interpret `0x01` as success, lock, readiness or power state. The `0x12`
  call belongs to the type-`0x11` path when capability flag `+0x4736A` is
  zero (the flag is `1` on successful `0x02` capability read and `0` on
  failure); the native driver does not invoke it.

Filter register `0x40` helpers preserve unrelated bits while updating only
the corroborated TS-input bits 0–1 or filter-run bit 3. The filter reset
request is kept separate; no cross-model register snapshot/restore behavior
is assumed. The UB320-i's captured `0x1FFF` values for registers `0x41`
and `0x43` are not assigned a PLEX-specific purpose.

The host regression suite also checks the captured filter-preparation
success-path ordering: request `0x09` for channel 0/mode 1; read/modify/write
register `0x40` to enable TS input; write `1F FF` to each of `0x41` and
`0x43`; then issue the opaque `0x0A` query and retain its raw response. This
is an in-test call sequence, not a new production initializer. The exact
retry count/loop around the two `0x1FFF` filter-word writes remains unresolved,
so no retry behavior is invented here and the captured word purpose remains
unassigned.

These helpers are not called from probe, startup, or disconnect paths. They
do not send USB commands by themselves, do not configure PID tables, and do
not start a stream. In particular, the KWorld startup ordering must be
preserved in any future integration: allocate/start the host reader, issue
`0x06`, then set filter-run bit 3. No physical hardware operation or live
bulk test is part of this change.

Run `make -C tests clean test` for request-encoding, status handling,
read/modify/write preservation, stream-command and opaque-query mock tests.
All tests use an injected mock I/O function and do not open USB devices.

## Tuner frequency selection (offline only)

The recovered x86/x64 KWorld frequency table is implemented as a pure helper
in `ub320i_tuner.h`. It contains 56 entries for ISDB-T channels 13–68
(473000–803000 kHz). The vendor's matching tolerance is reproduced exactly:
a requested frequency must be within ±1000 kHz of a table center; values
outside that range are rejected rather than rounded or clamped.

The mockable `ub320i_transport_tuner_set_frequency()` helper performs the
captured channel-zero sequence:

1. Encoded tuner selector `0xC0:05 = 0x70`.
2. Encoded tuner selector `0xC0:06 =` the table's first channel byte.
3. Encoded tuner selector `0xC0:07 =` the table's second channel byte.

Each byte is sent through the reconstructed `0xEE:02` gate-open,
`0xC0` write, and `0xEE:02` gate-close sequence. It waits 30 ms after
all three writes, matching the vendor frequency routine. The code retains
vendor-encoded bytes `0xEE` and `0xC0`; it does not claim physical 7-bit
I²C addresses or measured electrical bus behavior.

The header is included by the kernel module so the target kernel compiler
checks it, but **the warm-device probe and startup path do not call it**.
No tuner command is sent by ordinary module binding. Successful mocked
register writes prove neither tuner lock nor reception.

Run `make -C tests clean test` to check all 56 table entries, the exact
±1000 kHz acceptance boundary, rejection outside the supported range,
the channel-22 register values and the three gate-wrapped write triplets.
Failure tests confirm that a failed target write still attempts gate closure,
and that a failed gate-open does not continue to the target write.

The channel-tune helper now includes the final ungated
`0xEE:0x01 = 0x02` write after the 30-ms settling delay, as seen at Windows
driver VA `0x1A78C`. The three gated `0xC0:0x05..0x07` selector writes alone
are not the complete tune sequence.

## Frontend lock and signal-level reconstruction (offline only)

The original Windows x64 driver exposes two getters:

- VA `0x15284` calls VA `0x1AEDC`. For channel zero, the predicate reads
  encoded address `0xEE`, register `0x32`, and returns true only when
  `(value & 0x0A) == 0x0A`. Nonzero channel indices return false without a
  read. The meaning of the two individual bits is not established.
- VA `0x1520C` calls VA `0x1AF28`. It first requires the same predicate,
  then reads `0xEE:0x20..0x22`, `0xEE:0xD8`, and `0xEE:0xD9`. Bit 2 of
  register `0x21` selects one of two calibration tables. The raw level is
  `((reg_D8 & 0x03) << 8) | reg_D9`.

The two threshold/output tables are reproduced exactly in
`ub320i_frontend_status.h`. Values below the first threshold return 100;
values at or above the final threshold return zero; each interval
`[threshold[i], threshold[i + 1])` returns its corresponding table value.
This is the vendor's 0–100-scale output, not a dBm measurement. The mode bit
and lock-bit meanings remain unnamed.

The transport helper reads each register separately using the existing
10-attempt, 10-ms retry policy. It returns transport errors explicitly and
leaves the caller's strength output unchanged on error; the Windows getter
collapses failed reads to zero. The helper is compiled and host-tested but is
not connected to probe, startup, a DVB frontend, or hardware.

Run `make -C tests clean test` to check both calibration tables, interval
boundaries, the lock predicate, exact register-read order, nonzero-channel
behavior, and retry/error handling.

## Bulk-reader queue lifecycle model (offline only)

The Windows x64 disassembly reconstructs a host-reader setup with eight transfer
contexts and a `0x0FA0`-byte transfer size. The host reader is prepared before
the device-side stream-channel start request `0x06`. During teardown,
request `0x07` precedes cleanup of the old reader resources.

The mockable lifecycle model in `ub320i_stream_queue.h` captures the resource
ordering without allocating real URBs or issuing USB commands:

1. Allocate every queue slot.
2. Submit every initial read only after all allocations succeed.
3. On an allocation or initial-submit error, cancel submitted slots in
   reverse order and release allocated slots in reverse order.
4. On a successful completion, re-submit that slot while the queue is running.
   A failed re-submit transitions the model to `FAILED`; the owner must
   schedule teardown rather than retrying automatically.
5. Teardown synchronously cancels remaining in-flight slots before releasing
   any buffers/URB resources.

The model is included by the kernel module so the target compiler checks it,
but it has **no probe, startup, completion or disconnect caller**. Its
callbacks are deterministic test seams, not a production USB adapter. In
particular, they do not implement the spinlock/anchor/reference-count and
disconnect synchronization required by a real asynchronous URB completion
path. The future adapter must supply those rules, use DMA-capable transfer
buffers and prevent completion callbacks from re-arming a queue after stop.

The model does not send device request `0x06` or `0x07`, does not alter filter
register `0x40`, and does not make the stream active. Preserve the reconstructed
KWorld order in a later integration: prepare the host reader, issue `0x06`,
then set filter-run bit 3. For teardown, issue `0x07` before killing/freeing
the stream resources. No experimental command is permitted by this helper.

Run `make -C tests clean test` to exercise the captured eight-slot /
`0x0FA0` shape, allocation and submit rollback, completion re-submit,
failed-queue shutdown, reverse-order cancellation/release and restart after
stop.

## Real USB bulk-URB adapter (dormant; not hardware-enabled)

The kernel-compiled adapter in `ub320i_bulk_urb.h` now owns a real usbcore
bulk-IN reader implementation for the captured endpoint `0x81`: eight URBs.
The vendor reader setup supplies a nominal `0x0FA0`-byte length. The Windows
URB builder rounds that length up to an endpoint-max-packet multiple; the
captured endpoint `0x81` has a 512-byte max packet, so the submitted transfer
length and DMA-coherent buffer size are 4096 bytes. Linux now reads the active
endpoint descriptor and applies the same rounding before allocating or
submitting the URBs.

The adapter provides explicit init, start-reader, stop-reader and destroy
operations. It allocates every URB and coherent buffer before submitting the
initial set, anchors submitted URBs, and assigns a monotonically increasing
sequence to each submission. Completion callbacks stage their bytes and
schedule one shared drain worker; that worker consumes only the next expected
sequence, retaining empty completions as ordering positions. This prevents
concurrent completion callbacks from reordering chunks before the framer.
After the consumer has finished with a staged buffer, the corresponding URB is
re-submitted with `GFP_ATOMIC`. Terminal transfer/consumer/resubmit errors are
recorded without inventing retries. Stop prevents re-arming, synchronously
kills submitted URBs and cancels the drain worker before buffers are released.
Allocation or initial-submit failure rolls back all resources.

On a terminal completion-status, overflow, consumer, or re-submit error the
adapter records `failed` and the first `last_status`. An optional owner error
handler can be installed with `ub320i_bulk_urb_set_error_handler()` before
starting the reader. It is invoked at most once in process context on the
reader's ordered workqueue. The handler must only schedule teardown on a
different workqueue or otherwise defer it; it must not synchronously stop or
destroy this reader, because that would wait for the current work item.
Explicit stop suppresses pending notifications and synchronously cancels both
the drain and notification work before releasing buffers. Initial-start
rollback does the same. The adapter still does not automatically issue the
device-side `0x07` command: the eventual device owner must perform the
device-specific shutdown sequence and then stop the host reader. This owner
callback is an integration seam only; it is not connected to probe or DVB
registration.

The host regression suite exhaustively checks all 40,320 completion
permutations for the eight-slot ring. It also explores all 128 placements of
the drain worker between completion events for every permutation, for
5,160,960 deterministic schedules. Each schedule must consume every slot
exactly once in submission order and finish with no drain left scheduled.
These tests validate the order-bookkeeping state machine under every
completion ordering and worker-placement boundary; they do not replace
runtime stress testing with real USB completions or prove hardware streaming.

The data callback runs in process/workqueue context and may sleep, but it must
not retain the supplied staging buffer after returning or synchronously
stop/destroy the reader.

**This is transport infrastructure only.** The adapter is included by the
kernel module for target compiler checking but is not instantiated or called
from probe, startup or disconnect. It does not send request `0x06` or `0x07`,
does not change filter register `0x40`, and does not connect the framer,
decryption or DVB layer. The next integration must arrange the captured order:
prepare the reader, send `0x06`, then set filter-run bit 3. Teardown must send
`0x07` before stopping/freeing the reader. No physical streaming test is
claimed by this change.

## Captured startup state machine (opt-in)

`ub320i_transport_run_startup()` models the known index-zero portion of
the main Windows initialization routine at VA `0x164DC`:

1. Run GPIO mode-nonzero (`0x0C00`, 80 ms, `0xF4F4`, 100 ms).
2. For type `0x11`, run `0x10FF/0x1000/0x10FF`, with 50 ms after each update.
   Type `0x16` skips this pulse group.
3. Run the ten-attempt `0x02 / wValue=0x095A` capability check. A response
   with leading status byte `0x00` is a protocol-level unsupported result,
   not a USB transfer failure. It is recorded in the report and does not abort
   startup.
4. Invoke the secondary helper at VA `0x1A6C4` once. If it succeeds, skip
   recovery and continue to the later Windows initialization path.
5. If it fails, run `0x0400` / 30 ms / `0xF000`, GPIO `0x0808`, wait
   200 ms, run mode-nonzero again, and invoke the secondary helper a second
   time.
6. If the second invocation also fails, run mode zero again. The final
   `0x0808` / 1-second operation is conditional on Windows state bits
   `0x02` and `0x10`; the Linux caller currently passes zero because no
   verified Linux source for that Windows extension byte exists.

The capture shows three helper invocations across two top-level initialization
runs: one aborts on its first operation after ten unsuccessful attempts; the
recovery call in that run succeeds on attempt five; the next top-level run
succeeds on attempt ten. The two complete runs each write all 19 `0xEE`
registers and all eight gated `0xC0` registers. Every operation uses up to ten
attempts with 10 ms intervals; a failed operation aborts its current group
rather than replaying the whole group.

The later `0x13` parameter initialization is exposed separately as
`ub320i_transport_parameter_initialize()`. It requires the 16 per-device
high bytes and repeated high byte as caller inputs. The capture's values are
used only as host-test fixtures; they are not embedded as device constants
because the Windows driver generates them dynamically. This function is not
called by the main startup routine or USB probe yet.

## Type-0x11 AES seed research helpers

The offline Windows analysis has now traced the property-ID-9 inputs and the
type-0x11 seed derivation. The application sends two 16-byte blocks: the first
is validated by the Windows driver, while the second is supplied as a
PC/session-key input to AES derivation. The Windows application derives its PC
key from local Windows identifiers; Linux does not need to reproduce that
fingerprint because the second block is not checked against an allow-list.
A fresh random 16-byte value per device session is a plausible Linux
replacement, but it is not yet hardware-validated.

The driver combines the final AES-128 round keys of three inputs (selected AP
key, PC/session key, and device-information block) bytewise modulo 256. For
the type-0x11 path, the 16 dynamic high bytes for request `0x13` are the
bit-reversed bytes of this mixed seed. The 16 low bytes are generated by
bit-reversing `index * 8`; the four trailing entries repeat the final high
byte with low byte `0x1e`. The helper in `ub320i_crypto.h` contains the
host-testable byte mapping and mixing routines, and uses Linux
`aes_expandkey()` to extract AES-128 round 10 in kernel builds.

The captured packet transform is now implemented as a host-testable
helper in `ub320i_stream.h`. The disassembled vendor routine at VA
`0x19AE4` establishes the exact buffer layout:

1. Copy bytes 0–6 unchanged.
2. For block 0, AES-encrypt source bytes 7–22.
3. For blocks 1–11, use the previous output block's final byte as input byte
   0, followed by the next 15 source bytes.
4. Write each 16-byte result at offset `7 + 15 * block_index`.

The transform uses forward AES-128 (the mode-0 context at device-extension
offset `+0x46ED4`) and supports exact in-place or separate source/destination
buffers. Twelve overlapping blocks cover bytes 7–187. The new host test uses
a mock block callback to verify the packet boundaries, all 12 block calls,
the one-byte chain and in-place behavior. The CPU-only kernel KAT additionally
checks a full synthetic 188-byte output packet against an independent
AES-128-ECB reference computation using a synthetic key and deterministic
input bytes.

This validates the software block layout and AES invocation against the
static reconstruction; it does **not** yet validate a real tuner stream or
MPEG-TS contents. The exact Windows call-site and per-block mapping are
recorded in [the type-0x11 packet transform reconstruction](../docs/TYPE11-PACKET-TRANSFORM-RECONSTRUCTION-2026-11-30.md).
The transform is now connected to the dormant host-side stream runtime described below; it is not activated by probe or connected to a DVB demux.

A separate `ub320i_crypto_kat.ko` module runs only CPU-side known-answer
tests for AES-128, final-round-key extraction, synthetic three-key seed
mixing, `0x13` byte mapping and the synthetic packet transform. It has no USB
ID table and sends no USB requests; it can be tested without the tuner
attached. It is not installed by `make install` and is separate from the
hardware firmware-loader module. After building, it can be run independently
(with no tuner attached):

```bash
sudo insmod kernel/ub320i_crypto_kat.ko
dmesg | tail -n 10
sudo rmmod ub320i_crypto_kat
```

The expected log line is
`UB320-i crypto KAT: PASS (AES-128, round-10, seed, session, framer, sync and 188-byte record transform)`.
The module exits initialization with an error if any AES, seed or record
vector fails.

## Explicit type-0x11 crypto-session inputs

`ub320i_crypto_session.h` contains the private derivation helper for the
type-0x11 mode-0 packet context and matching dynamic `0x13` parameter values.
The AP key remains explicit because Windows property ID 9 validates its first
16-byte block against the challenge/candidate state. The second 16-byte block
is only an AES input and is not checked against that candidate table. The
Linux helper `ub320i_crypto_session_derive_random_from_config()` now
generates a fresh 16-byte value with the kernel CSPRNG, uses it to derive the
session, and wipes it immediately. This follows the static-analysis-based
Linux design, but acceptance by the physical tuner remains unvalidated.

The device-information input is now grounded in the captured read-only
EEPROM request. Windows issues vendor-IN request
`C0 0C 00 00 00 00 3A 00` and receives 58 bytes into its device extension at
`+0x5E0`: one status byte followed by a 57-byte EEPROM payload. A separate
Linux ASV5211 driver for SKNET MonsterTV HD documents the same `0x0C`/`0x3A`
read as EEPROM and defines the payload layout (magic, VID/PID, strings,
padding, flag); this is cross-model corroboration only, not a source for
UB320-i GPIO or tuner sequencing. The crypto routine reads:
- 8 bytes at extension `+0x611` (configuration response offsets 49–56)
- 2 bytes at `+0x5E3` (response offsets 3–4)
- 2 bytes at `+0x5E5` (response offsets 5–6)
- fixed suffix `EF 00 EE FB`

The supplied capture contains `1B 80` at response offsets 3–4,
`B3 20` at offsets 5–6, and eight zero bytes at offsets 49–56. Thus the
captured device-information AES input is
`00 00 00 00 00 00 00 00 1B 80 B3 20 EF 00 EE FB`.
The helper `ub320i_crypto_build_device_info_from_config()` first validates
status `01`, EEPROM magic `AE 36`, and the expected UB320-i VID/PID
`1B80:B320`, then extracts these fields from the complete response. It does
not synthesize them from USB descriptors. `ub320i_transport_read_device_config()` issues the
read-only request once and rejects short responses without modifying the
caller's output buffer.

The dormant `ub320i_stream_runtime_init()` retains its deterministic
AP/PC-key form for tests and controlled callers. The additional
`ub320i_stream_runtime_init_random()` accepts an explicit AP key and raw
58-byte configuration response. The runtime convenience initializers that
silently selected the candidate normal/default AP key have been removed;
runtime setup now requires an explicitly supplied AP key. The CPU-only KAT
still exercises candidate-key derivation using synthetic inputs without
logging or retaining the random input. None of these paths has been validated
against a live device.

The config-read helper and runtime remain disconnected from probe. No
`0x0C` request, `0x13` write, GPIO operation, endpoint `0x81` submission,
or DVB registration is activated by this change. Keep `enable_startup=false`
and the URB reader dormant until the AP-key selection and device-side behavior
are validated.

## Session-derived `0x13` transport bridge (mock-tested; not connected to probe)

`ub320i_crypto_session_transport.h` joins an initialized private crypto
session to the existing captured `0x13` parameter-write helper. It obtains
the 16 high bytes and repeated final high byte from the session accessors,
then delegates the exact 16-entry plus four-repeat sequence to
`ub320i_transport_parameter_initialize()`. The temporary high-byte array is
explicitly wiped when the helper returns.

The CPU-only KAT exercises this bridge with an injected mock I/O callback. It
checks all 20 request values and setup fields, the initial 30 ms delay, and
that a failed parameter exhausts the existing retry count and aborts the
remaining sequence. No USB control transfer is made by the KAT.

**The bridge is not called from probe, startup, stream setup, or disconnect.**
It is a compile-tested and mock-tested building block only; it does not show
that a random Linux session is accepted by the physical tuner. Keep
`enable_startup=false` and the URB reader dormant until the operational path
has been reviewed and hardware validation is explicitly scheduled.

## Generic chunked bridge-table restore writer (mock-tested; dormant)

`ub320i_transport_bridge_write_block()` reproduces the Windows helper at VA
`0x15BD8`. It sends sequential request-`0x05` writes in chunks of at most
three bytes, advances the register selector by each actual chunk length, and
optionally skips an individual chunk only when every byte in that chunk is
zero. It stops on the first failed control transaction without adding retries.

The paired helper `ub320i_transport_read_pid_filter_snapshot()` reads the
65-byte channel image (`0x00..0x40`) in one status-prefixed request-`0x04`
transaction. Tests check the read length, payload copying, channel-one
selector encoding, failure handling, and bounds. The writer tests check chunk
packing, register advancement across skipped zero chunks, the non-skipping
mode, range validation, and fail-fast behavior.

**Both remain offline transport primitives.** No per-channel snapshot is
owned by the Linux device state, and neither helper is called from probe,
startup, PID-list programming, or stream setup.

## BDA PID property dispatch and PID-list parser (static/pure; dormant)

The archived Windows dispatcher at VA `0x15704` reads its internal selector
from `[r13+0x10]` at VA `0x15784`:

- Selector 1 accepts an even-length PID array, divides the byte length by two,
  and calls VA `0x16C78` (call at `0x15894`). The handler requires a
  non-NULL array, nonzero parent context state at `+0x680`, and at most 32
  entries. It zero-fills the unused entries and writes all 32 PID slots.
- Selector 2 requires exactly eight bytes and calls the single-PID handler
  VA `0x17758` (call at `0x15849`).

These are internal dispatcher selectors, not identified public property IDs
or GUID values. `ub320i_pid_list_property_parse()` implements only the
selector-1 payload decoding: even-length validation, up to 32 little-endian
16-bit PIDs, preservation of all 16 bits, and zero-fill of unused slots.
The separate parent-context precondition at `+0x680` is not part of this
pure parser. Windows allocates this field as zero at VA `0x12E58`, then the
type-`0x11` initialization routine sets it to 1 at VA `0x1698D`. The
request-`0x0A` fold independently controls `+0x684`; in the supplied
capture its successful `01` reply sets `+0x684=1`, bypassing PID-table
writes. This does not prove that all PIDs are present in the resulting stream.
The parser does not issue request `0x05`, program the filter table, or change
reader/channel state. The existing
`ub320i_single_pid_property_parse()` remains a separate exact-eight-byte
parser for selector 2.

## 32-entry PID filter-table writer (mock-tested; dormant)

`ub320i_transport_program_pid_filter_table()` implements the separate
Windows BDA PID-list path recovered from the archived driver. It accepts up
to 32 16-bit entries and writes all 32 slots, zero-filling unused entries.
Each PID is encoded high byte first in request `0x05` at register
`2 * index`, covering register pairs `0x00..0x3F`. Channel index one uses
the vendor's alternate register-selector bit-7 encoding; channel zero is the
UB320-i path observed in the capture.

The host tests verify all 32 addresses and payloads, high-byte-first packing,
zero-fill writes (including a completely empty list), channel-one selector
encoding, input validation and immediate abort on the first failed write.
The helper adds no retry policy because the recovered `0x15B50` routine also
stops at the first failed register write.

**This is a transport primitive only.** It is not connected to a BDA property
handler, probe, startup, or stream lifecycle. The original Windows caller has
additional object-state preconditions; the Linux driver does not yet recreate
that property/control flow. No PID table is sent to the tuner by this helper
unless a future caller explicitly invokes it.

## Downstream uses of request-`0x0A` state fields (static analysis)

The fields assigned by the type-`0x11` initialization call at VA `0x16939`
have additional references in the Windows driver. The same initialization
routine sets `+0x680=1` at VA `0x1698D` and clears parent flag `+0x688`
at VA `0x16994`:

- Device-context byte `+0x6D0` is checked when the asynchronous transfer
  helper returns `STATUS_INVALID_PARAMETER` (`0xC000000D`). If it is not 1,
  the transfer context length is changed to `0x1000` before error handling
  continues; if it is 1, the ordinary error path is followed.
- Device-context dword `+0x684` suppresses the 32-entry PID-list table write
  when it equals 1. In the state-2 callback buffer scan, the same value selects
  search start offset `0x200`; otherwise the state-derived offset is used
  (`0x40` for state 2).

These uses are recorded as raw data-flow only. They do not establish semantic
names for either field. In particular, neither is documented as tuner lock,
readiness, or reception state. Linux has no production caller for this
initialization sequence, and these fields are not added to Linux device state.

## Channel-zero filter preparation coordinator (mock-tested; dormant)

`ub320i_transport_prepare_channel0_filter()` composes the captured
success-path sequence through injected transport I/O:

1. Reset channel zero using request `0x09`, mode one.
2. Read/modify/write bridge register `0x40` to enable TS-input bits 0–1,
   preserving unrelated bits.
3. Write the captured `0x1FFF` values to filter words `0x41` and `0x43`.
4. Issue request `0x0A` and return its raw byte without interpreting it.

The host test checks the exact request order and encodings, as well as early
abort on failures at filter reset, register read/write and the final opaque
query. The `0x1FFF` values are retained as capture-backed writes; their
board-specific functional purpose is still unknown.

**This helper has no production caller.** The stream lifecycle coordinator
places this filter-preparation stage before the 20 session-derived request-0x13
writes. When the caller explicitly indicates that the type-0x11 capability
probe failed, the coordinator can issue the captured opaque request `0x12`
between those stages; its one-byte response is ignored as in the Windows
caller. It then starts the host reader, issues channel-start `0x06`, and
enables the filter-run bit. The coordinator remains dormant and is not called
by probe or DVB feeds. It does not tune the tuner or establish the prerequisite
GPIO/secondary startup state.
Do not interpret the `0x0A` reply as readiness or tuner lock.

## Single-PID property payload parser (host-tested; not connected)

`ub320i_pid_property.h` parses the exact 8-byte BDA property payload used by
the archived handler at VA `0x17758`. It preserves the opaque byte at offset
2 and the unused byte at offset 3, masks the little-endian PID to 13 bits,
and reproduces the observed arithmetic on the little-endian dword at offset
4: ceiling division by five, clamp to 40, and substitute one for zero.

The parser calls the derived dword result only `bounded_value`; its actual
downstream semantic role remains unknown. The host tests cover byte order,
PID masking, all rounding boundaries, zero/max clamping, and invalid lengths.
The firmware-loader translation unit includes the header for kernel compiler
coverage.

**Pure parsing only:** the parser is not called from probe or a BDA property
handler. It does not issue any bridge request or change device state.

## Callback-driven PID snapshot recovery (mock-tested executor; dormant)

The Windows callback/state branch at VA `0x17960` uses per-channel state
`+0x3AC`, active marker `+0x3A8`, and counters `+0x3BC`/`+0x3C0`.
State 1 copies a bounded slice from per-channel buffer `+0x40A`; after the
copy it overlays caller-buffer offsets `+1..+4` with extension bytes
`+0x40C`, `+0x40B`, `+0x40E`, `+0x40D` respectively, and reports the byte
count through the separate output-length pointer. The pure decision result now
exposes both the capped length and this exact overlay order; it still does not
copy the buffer. State 2 compares counters and,
when changed, calls helper `0x1AEDC`. A true predicate returns state 2; a
false predicate changes state to 4. Other states enter common active-channel
handling. The predicate's meaning is unknown.

`ub320i_callback_recovery.h` models those branch decisions only. Its state
field is kept as a 32-bit value, matching the recovered dword at channel
record offset `+0x04`; unknown high-bit states are not truncated into known
state-1/state-2 cases. It also
computes the state-1 returned length from bytes `+0x40B/+0x40C`, including the
three-byte addition and `0xB7`/caller-length caps, and evaluates the channel-zero
predicate from a successful read plus mask `0x0A`. These are pure helpers; the predicate's bit meanings remain unknown. The
transport-backed `ub320i_transport_callback_predicate()` now performs the
channel-zero request-`0x02` read at encoded address `0xEE`, register `0x32`,
using the ten-attempt/10-ms retry helper, then applies the pure mask test.
It returns false for nonzero channels and has no production caller.
`ub320i_callback_channel.h` describes the two per-channel records at
extension `+0x3A8 + channel * 0x11C`: active marker `+0x00`, state dword
`+0x04`, producer/consumer counters `+0x14/+0x18`, 65-byte snapshot `+0x1C`,
and 183-byte buffered result `+0x62`. Compile-time host assertions verify the
full `0x11C` stride and every recovered offset. Reserved spans remain opaque.

`ub320i_callback_buffer.h` provides a bounds-checked copy helper for the
state-1 source slice and exact four-byte overlay. It requires destination
capacity of at least `max(copied_length, 5)` and sufficient source capacity.
It uses `memmove()`, so overlapping source/destination ranges are supported. The common active-marker branch compares against exactly `1`; other values are inactive.
A channel-layout adapter reads the length and metadata bytes directly from the
recovered `ub320i_callback_channel_state.buffered` array. Host tests cover both
the generic helper and the channel adapter; failed bounds checks leave both
destination and returned length unchanged. These helpers remain dormant and
have no live callback caller.

`ub320i_callback_executor.h` now models the subsequent active-channel
recovery sequence through injected synchronous callbacks:

1. Send channel stop request `0x07`.
2. Release the old reader and wait for all host work/URBs to quiesce.
3. Issue filter reset request `0x09` with the caller-supplied mode.
4. Restore that channel's saved 65-byte bridge image through the generic
   three-byte-chunk writer.
5. Prepare the new reader.
6. Issue channel start request `0x06`.
7. Clear parent/channel active markers only after successful restart.

The executor is host-tested and compiled through the kernel build. Tests cover
successful order, every failure stage, the requirement to release the host
reader even if request `0x07` fails, terminal handling of a potentially
partial snapshot restore, and cleanup of the newly prepared reader if request
`0x06` fails. The helper records original and rollback errors separately.

The failure policy is intentionally conservative, not a claim that every
Windows error edge is identical: any old-stop/release failure prevents reset
and restart; a failed restore is terminal because it may have partially
modified hardware; no automatic retry is attempted. The helper has no USB,
URB, buffer-copy, lock, probe, startup, or production caller. It requires the
owner to serialize calls and provide synchronous resource callbacks. The
saved image remains per-channel runtime state, not a fixed startup table.

## Callback handler orchestration (mock-tested; dormant)

`ub320i_callback_handler.h` connects the recovered per-channel state record,
state decision, channel-zero predicate transport, state-1 bounded buffer copy,
and recovery executor into one injected orchestration path. It preserves the
Windows branch order: state 1 copies/delivers before common recovery; state 2
with equal counters returns immediately; changed counters update the consumer
counter before predicate evaluation; a true channel-zero predicate returns
state 2; false (including read exhaustion) transitions to state 4; nonzero
channels take the false path without an I2C read. Other states use the common
active-marker check.

The state field is retained as a 32-bit DWORD. The owner must hold the
per-channel lock across the call. The executor's `clear_active_markers`
callback must clear the device-level extension flag at `+0x688` and the
per-channel active marker. The handler also clears its channel record after
a successful executor return. This code has no production caller and performs
no direct USB or URB operations.

## Stream activation lifecycle coordinator (mock-tested; dormant)

`ub320i_stream_lifecycle.h` coordinates the captured parameter/filter/reader
sub-sequence through injected callbacks. The owner must still complete the
GPIO/secondary startup and tuner/demodulator initialization first. PID-table
programming is not represented because its full setup remains unresolved.

1. Prepare channel zero: request `0x09`, register `0x40` TS-input RMW,
   filter-word writes to `0x41`/`0x43`, then opaque request `0x0A`.
2. Optionally issue opaque request `0x12` when the caller explicitly reports
   that the type-0x11 capability probe failed; its one-byte response is ignored.
3. Initialize the 20 session-derived request-`0x13` parameters.
4. Start the host bulk reader.
5. Start channel zero with request `0x06`.
6. Set filter register `0x40` run bit 3.

The kernel-only `ub320i_stream_device` adapter at the end of
`ub320i_stream_runtime.h` now binds those callbacks to the existing concrete
operations: `ub320i_crypto_session_initialize_parameters()`,
`ub320i_transport_prepare_channel0_filter()`,
`ub320i_stream_runtime_start_reader()`, request `0x06`, and the register
`0x40` run-bit update. The opaque `0x0A` byte is retained without
interpretation. Its `start()` and `stop()` methods are explicit caller
operations; neither is invoked from probe, and the adapter does not provide
the missing PID-table setup, GPIO startup or tuner/demodulator initialization.
The adapter serializes lifecycle transitions with its lifecycle mutex
and drains asynchronous reader-error cleanup before a new start. A terminal
reader error queues owner teardown on the system workqueue; that worker sends
the captured channel-stop operation and then synchronously stops the host
reader. The reader callback never stops itself.

For normal unregister while USB is live, `destroy()` sends channel stop
(`0x07`) before quiescing the reader. For physical USB disconnect, use
`ub320i_dvb_core_unregister_disconnected()`: it first drains in-flight
frontend tune/status operations, then stops host URBs without sending a
control request to the vanished device. Feed-stop callbacks become no-ops
after this terminal transition, allowing DVB core to release feed objects
safely. If host-reader quiescence fails, the disconnected unregister returns
the error and retains owner state for retry.

The owner must serialize explicit `start()`, `stop()`, and `destroy()` calls:
`destroy()` is terminal, must not race an explicit operation, and no new
operation may begin once destruction starts. This is an owner-level lifetime
requirement, not a guarantee supplied by the lifecycle mutex alone.
`ub320i_stream_device_destroy()` marks the owner as shutting down, stops the
lifecycle, detaches the reader callback and drains pending owner work. The
borrowed runtime and transport must remain alive until destroy returns
successfully; the owner must not free the device context or those borrowed
objects while an explicit operation is in flight.

On shutdown it sends the channel stop operation (`0x07`) before stopping and
freeing the host reader. The channel is marked potentially active before
request `0x06` is issued: a failed or incomplete USB control transfer cannot
prove that the device rejected the command, so rollback still attempts `0x07`.
It preserves ownership flags when cleanup fails so a later stop can retry.

Any failed start latches the coordinator in `FAILED`, even when host cleanup
succeeds. The earlier parameter and filter-preparation stages contain multiple
state-changing transfers; a failure can leave a partially applied device
configuration. Since no reset/rollback sequence for those writes is proven,
another start returns `-EUCLEAN` until the owner independently resets the
device and initializes a fresh lifecycle. A stop that merely finds no owned
host/channel resources does not clear this failed-start latch. The reader-start
callback is required to roll back all partial host resources when it reports
failure.

The host regression test injects mock callbacks and checks the exact success
order, ambiguous channel-start rollback, retained ownership/retry after a
failed stop, and fail-closed behavior after parameter/filter/reader/channel/
filter-run failures. It does not instantiate URBs or issue USB requests.
Filter-run disable is intentionally not added to shutdown because its
teardown semantics are not established by the capture. The separate shutdown
`0x13` requests with value `0x00FF` are also omitted; their role is still
unknown.

**This coordinator has no production call site.** The real bulk reader,
channel commands and filter operations remain disconnected from probe,
startup and disconnect. It is a software lifecycle model, not evidence that
the proposed random session is accepted or that the resulting records form
valid MPEG-TS. Keep `enable_startup=false` and the URB reader dormant.

## Type-0x11 framed decrypt pipeline (target-VM CPU KAT passed; composed into dormant runtime)

`ub320i_crypto_pipeline.h` composes the existing incremental record framer,
the captured sync-marker normalization and the mode-0 AES transform. Its
input is arbitrary-sized endpoint data chunks. It confirms three `0xC7`
markers at 188-byte spacing, clears bit 7 of each record's first byte
(`C7 → 47`), applies the twelve-block overlapping AES transform in place,
then synchronously calls a record consumer.

The pipeline is compatible with the dormant ordered bulk-URB worker callback.
The consumer runs in process context, must consume or copy the record before
returning, and must not retain the internal buffer. The pipeline borrows the
crypto session; the caller must stop the reader and destroy the pipeline
before wiping the session.

The expanded CPU-only KAT feeds three deterministic synthetic device records
across a split chunk boundary and checks that all three records are emitted
with the expected transformed bytes and normalized sync marker. This KAT
passed on the target Ubuntu 24.04 VM with kernel `6.8.0-151-generic` on
2026-11-30. It tests the software composition only: it does not establish
valid MPEG-TS, and it does not parse PAT/PMT or continuity counters.

The pipeline is composed with the real URB adapter and validated TS sink by
`ub320i_stream_runtime.h`, but the runtime is not called from probe, startup,
or disconnect. It does not send request `0x13`, request `0x06`/`0x07`, or
change filter register `0x40`. The random session key remains a
static-code-flow-based proposal pending physical-device validation. Keep
`enable_startup=false` and the URB reader dormant.

## Captured bulk device-record framing

The USBPcap capture contains 188-byte vendor records marked with `0xC7`.
These are **not yet established as MPEG-TS packets**: the transform preserves
the first seven bytes, and `0xC7` is not the MPEG-TS sync byte `0x47`.

The incremental host-testable framer in `ub320i_bulk_framer.h` handles
arbitrary completion chunk sizes, confirms sync using three `0xC7` markers
188 bytes apart, and keeps incomplete bytes across calls. It recognizes the
one exact duplicate-tail pattern found in the capture (16 bytes identical to
the preceding record's final 16 bytes, immediately followed by the next
`0xC7` marker). Other alignment failures return to marker-based resynchronization.
Finishing a stream discards an incomplete final record instead of fabricating
a padded 188-byte record.

A capture-backed regression is now part of `make -C tests clean test`. It
parses `capture/ub320i-full-session.pcapng`, reconstructs non-empty bulk-IN
completion payloads for bus 1/device 8/endpoint `0x81`, and feeds those bytes
through the C framer. The capture contains 865 successful 4096-byte
completions plus one cancelled 2048-byte completion with a recorded payload,
for 3,545,088 total bytes. The framer recovers 18,856 complete device records,
removes one verified duplicate 16-byte tail block, and discards the 144-byte
incomplete ending. The non-zero-status completion is included because the
USBPcap record has a non-empty `dataLength`; its status is reported separately
by the test rather than silently omitting the captured bytes.

This validates offline reassembly of the supplied capture, not a live Linux
URB stream. The framer and AES transform are composed with the USB
bulk-completion adapter in the dormant runtime; that chain is not activated by
probe and is not connected to a DVB demux.
See [the detailed bulk-record reconstruction](../docs/BULK-RECORD-FRAMING-RECONSTRUCTION-2026-11-30.md).

To keep the GPIO operations disabled, use the normal module load with no
parameter. The optional parameter `enable_startup=1` executes the captured
startup segment on the warm device and is intended only for a later deliberate
hardware bring-up after physical GPIO/polarity review. **Do not enable it for
the current build/test checkpoint.**

Run the expanded host suite with:

```bash
make -C tests clean test
```

It covers protocol setup serialization, transport retries and gate handling,
the exact startup call branches, the capture-observed retry outcomes, the
dynamic `0x13` request vector and type-0x11 packet layout/chaining using a
mock AES callback. This remains CPU/mock-only validation; no hardware test has
been performed with the opt-in startup sequence.

## Build

On Ubuntu 24.04, install the matching headers and build tools:

```bash
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r)
make
```

The current revision passed GitHub Actions on commit
`b0fd4cab7882196214dbb455f3bacef3c735745f`: the `kernel-build` job completed
a `W=1` out-of-tree build and checked the `enable_startup` module parameter;
the `host-tests` job verified the recovered firmware digest and ran the full
host regression suite. The same source revision was built and installed on
Ubuntu 24.04.5 with kernel `6.8.0-151-generic`. The local `W=1` build
succeeded, the module loaded and unloaded cleanly, and the live parameter
reported `N`. The CPU-only crypto KAT also reported PASS. The warm tuner
bound as `1b80:b320`; its read-only register-2 response was status `01`,
ID `11 52` (ASV5211 type `0x11`). This warm-device observation does not
replace the pending cold-to-warm test of the final disconnect-callback
revision described below.

GCC emitted only a compiler executable-name warning (`gcc-13` versus
`x86_64-linux-gnu-gcc-13`; both report GCC 13.3.0). BTF generation was
skipped because `vmlinux` is unavailable; this did not fail the module
build. The installed firmware SHA-256 was
`46d0b61554f436516445a8afbc7114de434cc7d13a8bc964cb870d68c090967`.

Hardware validation was completed in two stages. The DMA-safe upload path
transferred all four captured firmware segments (10,240 bytes), after which
the device re-enumerated as `1b80:b320`. The final source revision, which also
includes the required USB `disconnect` callback, was then loaded against the
warm device; its read-only register-2 request returned status `01` and ID
`11 52`. A complete cold-to-warm cycle with this final callback revision has
not yet been repeated, so that lifecycle path remains a follow-up check.

## Install

From this directory:

```bash
sudo make install
```

This installs the module under the running kernel's `extra` directory and
the firmware at `/lib/firmware/ub320i.fw`, then runs `depmod -a`.

## Deliberate firmware-load test

**Binding this module starts the firmware upload immediately.** The upload can
start either when the module is loaded while the cold device is already
connected, or automatically when the cold device is plugged in after the
module has loaded. Do not install/load it or connect the tuner unless you are
ready to perform this test.

1. Connect the tuner in its cold `1738:5211` state.
2. In one terminal, start the kernel log monitor:

   ```bash
   sudo dmesg -w
   ```

3. In a second terminal, load the module:

   ```bash
   sudo modprobe ub320i_fw
   ```

   If the module was already loaded before the tuner was connected, USB
   modalias autoload should bind it when the device appears.

4. Confirm that the device disconnects and re-enumerates as the warm ID:

   ```bash
   lsusb -d 1b80:b320
   ```

5. Check the kernel log for the read-only register-2 response. For the
   captured UB320-i, the expected data bytes are `11 52` (preceded by status
   byte `01`). The driver also recognizes the documented alternate `16 52`
   device type. With the default parameter value, no GPIO or tuner
   initialization is performed.

Do not run this test unless you are ready to upload firmware to the tuner.
If a transfer fails part-way through, unplug/replug or power-cycle the tuner
before retrying. This module does not attempt an undocumented recovery/reset
command. Do not add `enable_startup=1` for this test; the startup path is a
separate hardware operation and is not part of firmware-loader validation.

For Proxmox USB passthrough, prefer the physical USB port rather than the
vendor/product ID: the tuner changes from `1738:5211` to `1b80:b320` after the
firmware upload. The tested VM mapping used `host=1-6`; use the port path that
matches your own host's USB topology.

## Next implementation stages

1. **Build and host validation complete.** GitHub Actions passed the full
   host suite and `W=1` out-of-tree kernel build, including the
   `enable_startup` module-parameter check. The same revision was built,
   installed and loaded on Ubuntu 24.04.5 / kernel `6.8.0-151-generic`;
   the live parameter remained `N`, and the warm-device read-only chip-ID
   probe returned ASV5211 type `0x11`. The CPU-only crypto KAT passed.
   The final-revision cold-to-warm unplug/reconnect cycle is still pending.
2. Before any operational hardware run, review GPIO pin mapping/electrical
   polarity and prepare a controlled bring-up plan. Encoded bytes `0xEE`
   and `0xC0` remain unnamed pending board-level evidence.
3. Reconstruct the source of the dynamic `0x13` high-byte array; do not
   substitute the values from one capture.
4. Reconstruct bridge/pipe initialization, channel-filter programming and
   tuner-lock checks using the captured call paths rather than assumptions.
5. Validate the type-`0x11` seed and packet-transform helpers on the target
   kernel. The host mock and synthetic AES KATs do not replace a hardware
   stream test.
6. The ordered bulk-URB, framing, crypto, TS-validation and DVB composition
   seams are implemented and compile-checked, but remain dormant. Their
   end-to-end behavior still needs validation with a real device stream.
7. Identify the post-decryption record payload and prove how MPEG-TS packets
   are reconstructed. Then validate TS sync, PAT/PMT, continuity counters and
   service PIDs before activating the public DVB-core frontend/demux integration.

The current Linux host inventory established that Ubuntu 24.04.5 has DVB core,
DVB-USB and DVB-USB v2 modules available. The out-of-tree driver uses the
public DVB-core API for frontend/demux registration and its own ordered USB
bulk adapter: the DVB-USB v2 driver header is internal to the kernel source
tree, and its generic completion callback executes in URB completion context.


## Public DVB-core frontend operations (not registered)

`ub320i_dvb_frontend.h` now provides a compile-checked `SYS_ISDBT`
frontend-operations table using the public DVB-core headers. It advertises the
recovered 473–803 MHz channel grid and uses the complete tuner tune sequence.
The Windows BDA SignalPresent and SignalLocked properties both use the
`EE:32 & 0x0A` predicate, so Linux reports `FE_HAS_SIGNAL | FE_HAS_LOCK`
when it is true. The calibrated 0–100 value is BDA SignalQuality, exposed
through `read_snr` on DVB's 16-bit relative scale. The Windows BDA
SignalStrength property returns zero, so Linux leaves `read_signal_strength`
unset. The frontend does not claim unverified FEC/modulation capabilities or
infer `FE_HAS_CARRIER`, `FE_HAS_VITERBI`, or `FE_HAS_SYNC`.

The registration helper is not called from probe. Registration itself sends
no USB I/O, but subsequent userspace tune/status operations invoke tuner
writes and status reads. The caller must complete device startup first and
keep the transport context alive until `dvb_unregister_frontend()` and
`dvb_frontend_detach()` have completed. DVB adapter/demux registration
composition remains compile-checked but is not connected to probe; the
all-PID software-feed registration shortcut has been removed until full-TS
output and the device-side session path are validated.


## AP-key provisioning through the kernel keyring (not consumed by hardware yet)

The warm-device interface exposes a root-only, write-only sysfs attribute named
`ap_key`. Writing the literal command `load` asks the driver to find the
pre-provisioned Linux `logon` key with description `ub320i:ap-key` in the
writing process's keyrings. The sysfs store calls `request_key()` synchronously
in that process context; it does not search keyrings from USB probe or the
asynchronous warm-device worker. This avoids depending on unrelated worker
credentials. Ensure there is only one matching key visible in the caller's
thread/process/session keyring search path; normal key search permissions and
search order apply.

The payload must be exactly 16 bytes. The driver retains a kernel key
reference, not a copy of the key bytes. A future, explicitly reviewed stream
initializer can copy the payload under the key semaphore when it is ready to
use it; that copy must be wiped after session initialization. Revoking the
logon key causes later copies to fail with `-EKEYREVOKED`. Disconnect drops
the retained reference. Neither the payload nor derived key material is
printed or exposed through a read interface. The attribute accepts no raw key
bytes and does not activate startup, tuner programming, request `0x13`, channel
start, bulk URBs or DVB registration.

A privileged provisioning helper should add the 16-byte payload using the
kernel keyring API, for example `add_key("logon", "ub320i:ap-key", payload,
16, KEY_SPEC_SESSION_KEYRING)`, then write `load\n` to the warm interface's
`ap_key` sysfs attribute from the same process/session. Keep the payload out
of command-line arguments and logs. This path requires `CONFIG_KEYS`; if key
support is disabled, the store returns `-EOPNOTSUPP`.

The Linux 6.8 implementation uses the exported GPL `key_type_logon` and
`request_key()` interfaces and reads the payload only while holding the key's
read semaphore. This follows the kernel's own logon-key consumer pattern.

## DVB adapter and demux composition (not registered)

`ub320i_dvb_core.h` composes the public DVB-core adapter, demux, dmxdev,
frontend, and dormant stream runtime. The TS sink consumer forwards each
validated 188-byte packet to `dvb_dmx_swfilter_packets()`. The demux exposes
32 feeds and 32 filters, matching the Windows driver's confirmed maximum of
32 PID-list entries.

The registration API now has four caller-controlled forms:

- `ub320i_dvb_core_register()` accepts explicit AP and PC/session keys.
- `ub320i_dvb_core_register_random()` accepts an explicit AP key and creates
a fresh CSPRNG-backed PC/session key.
- `ub320i_dvb_core_register_operational_from_session()` connects the
managed first/last-feed owner to the concrete stream-device lifecycle. It
requires completed GPIO/secondary startup, tuner/demodulator initialization
and required PID-table setup before registration. It is not called from probe;
DVB feed activation and frontend tuning issue state-changing USB operations.
- `ub320i_dvb_core_register_managed_from_session()` transfers an already
prepared software session into the stream runtime, wiping the source session.
It still requires injected stream callbacks and registers software nodes only.
- `ub320i_dvb_core_register_managed_random()` adds the shared first/last-feed
owner and a CSPRNG-backed session, with device stream callbacks supplied by
the caller.
- `ub320i_dvb_core_register_managed_random_from_key()` obtains the AP key from
a retained `logon` key reference, copies it only for synchronous session
derivation, and wipes the temporary key buffer on every return path.

All forms require the validated 58-byte device configuration and explicit AP
key selection (the final form receives a retained logon-key reference). None
silently selects the candidate default AP key. The
managed feed owner keeps the software PID set synchronized with feed
identity: failed starts roll back the PID entry, final-stop errors detach the
feed/PID identity while retaining retryable stream ownership, and snapshots
deduplicate equal PIDs in first-seen order. PID 0 and PID 0x1fff remain ordinary
values; values above 0x1fff (including any possible all-PID sentinel) are
rejected rather than assigned unverified semantics.

This is still only software aggregation. The owner does not write the hardware
PID table; unused-slot, wildcard and empty-table semantics remain unconfirmed.
No production stream callbacks are wired, and none of these registration
entry points is called from probe.

The registration forms are not called from probe. Registration itself prepares
host-side state and DVB nodes; the injected feed callbacks and frontend
tune/status operations can cause hardware I/O. The caller must therefore
verify the effective AP-key profile, complete board-specific startup/tuner
initialization, and establish the required stream/PID behavior before exposing
the frontend.

The caller-provided `feed_start` callback must report success only after the
stream is fully active. If any part of activation fails or its outcome is
ambiguous, the callback must unwind what it can, retain ownership of anything
that still needs cleanup, and return an error. The `feed_stop` callback must
always quiesce the host reader before returning, even when the device-channel
stop request fails. This is required because DVB demux teardown closes feeds
before the stream runtime and demux storage are destroyed; a producer still
delivering packets must not race demux teardown.

There is an important teardown detail in the Linux 6.8 DVB core: dmxdev's
feed-stop path invokes the demux feed's `stop_filtering()` operation but does
not propagate its return value through `dvb_dmxdev_release()`. A failed
device-channel stop therefore cannot veto final demux teardown. The callback
must preserve the failed hardware-stop state in caller-owned storage, while
still synchronously stopping the host reader. The outer device owner must
retry or otherwise resolve that device-side stop before releasing its
transport/device ownership; it must not rely on the dmxdev release return
value to report the failure.

Both callbacks execute with `core->control_lock` held and must not recursively
acquire it. The caller must also handle first-feed/last-feed policy and
multiple simultaneous feeds; the core deliberately does not assume that every
feed starts or stops the physical stream independently.

Teardown unregisters the frontend, closes demux feeds, destroys the stream
runtime, releases the demux, and finally unregisters the adapter.

## MPEG-TS packet validation helper

`ub320i_ts_packet.h` provides a kernel-compatible, side-effect-free parser for
exactly 188-byte MPEG-TS packets. It checks the 0x47 sync byte, parses PID and
header flags, rejects reserved adaptation-field control, validates adaptation
field sizing, and bounds-checks optional PCR/OPCR/splice/private-data/extension
fields before reporting the payload range.

The helper is compiled with the kernel module and has independent host tests.
It is connected to the dormant runtime's decrypted-record callback, but is not
yet connected to a DVB demux. Passing synthetic packet tests does not establish
that the UB320-i type-0x11 decrypted output is valid MPEG-TS; that still
requires a real session and live/capture-derived decrypted payload.


## Stateful MPEG-TS accounting helper

`ub320i_ts_monitor.h` adds a per-PID, stateful accounting layer on top of the
188-byte structural parser. It counts payload and adaptation-only packets,
transport-error and scrambled packets, continuity gaps, repeated continuity
counters, and explicit adaptation-field discontinuities. Payload continuity
wraps modulo 16; adaptation-only packets do not advance the payload counter;
the discontinuity indicator clears the prior expectation.

A repeated continuity counter is reported separately as **ambiguous**, not
automatically classified as a duplicate: confirming a legal duplicate requires
byte-for-byte comparison with the previous payload packet, which this bounded
monitor intentionally does not retain. Null PID packets are excluded from
per-PID continuity tracking but remain included in payload/adaptation packet
counts. One monitor instance is intended for one stream; callers must serialize
push/reset access. Invalid packets do not update statistics.

The monitor is compiled by the kernel module and covered by host tests.
The dormant runtime connects it through the TS sink to decrypted records from
the ordered USB/URB path, but it is not connected to a DVB demux. Synthetic
tests do not prove the hardware output is valid MPEG-TS.


## Validated downstream TS sink

`ub320i_ts_sink.h` provides a synchronous record callback compatible with the
type-0x11 crypto pipeline. It runs the structural 188-byte parser, updates the
per-PID monitor, drops malformed records, and forwards only structurally valid
packets to a caller-owned consumer. It tracks received, accepted, rejected and
consumer-call counts, plus the parser's last error. The owner must serialize
access and keep the consumer context alive; callbacks must consume or copy the
record before returning.

This is an integration seam, not evidence of real transport-stream output. The
dormant runtime now supplies its session context and connects the sink to the
ordered USB/URB and crypto pipeline. It is still not connected to a DVB demux,
and no live tuner decryption test has been performed.


## DVB control-transaction serialization

The DVB core now shares one per-adapter mutex between demux feed start/stop
callbacks and frontend tune/status/signal callbacks. Each callback holds the
mutex for its complete high-level operation, so the multi-request tuner gate
open/write/close sequence and the multi-register status read cannot be
interleaved by another DVB operation.

The injected feed callbacks are invoked with this mutex already held. They
must not recursively acquire it. This serializes the DVB-originated control
operations; it does not yet provide the missing hardware feed implementation
or enable probe registration.


## Type-0x11 dynamic parameter transport

The captured Windows initialization sends 16 synchronous vendor-IN request
`0x13` operations. Each request has `wIndex=0`, `wLength=1`, and
`wValue=(parameter_high << 8) | parameter_low`. The low bytes are the
bit-reversed sequence for indices 0–15. The high bytes are the bit-reversed
mixed-seed bytes. Windows then sends four additional copies of the final
parameter word (captured value `0x391E` for this session). All 20 captured
responses are one byte, `0x01`.

`ub320i_transport_parameter_initialize()` implements this exact 16+4
sequence. The Windows call site applies an initial 30 ms delay; each
parameter transfer is then synchronous, expects one-byte status `0x01`,
and retries up to 10 times with 10 ms between failed attempts. The
kernel-only `ub320i_crypto_session_initialize_parameters()` wrapper copies
the derived high bytes to a temporary buffer, invokes this transport helper,
and wipes the temporary bytes. Host tests compare all 20 setup values with
the capture and exercise retry exhaustion.

The runtime exposes an explicit wrapper for this operation, but neither the
wrapper nor the transport helper is called by probe/startup. These requests
change device state and remain dormant pending a controlled hardware test.


## Independent ASV5211 reference cross-check (comparison only)

A separate open-source project, [Till0196/coax](https://github.com/Till0196/coax),
contains an independently implemented ASV5211 bridge package and a PLEX PX3
board backend. It is useful as a cross-check for bridge-level concepts, but
it is **not a UB320-i driver** and its board-specific protocol must not be
copied into this project without matching evidence.

The reference documents several bridge-level behaviors consistent with the
UB320-i reverse engineering:

- Vendor control commands share a firmware mailbox and must be serialized;
  bulk stream reads can proceed independently.
- The ASV5211 bridge exposes channel stream start/stop and filter control
  operations, including the 0x06/0x07 commands and filter control register
  0x40.
- Its channel-zero stream uses bulk endpoint 0x81.

The same reference also documents important differences that must remain
explicit:

- Its PX3 board family is a dual-tuner ASV5211/ASV5212 design (ISDB-S and
  ISDB-T), with two stream endpoints (0x81 and 0x82). The UB320-i work here
  is based on the KWorld single-device capture and currently uses only the
  confirmed endpoint 0x81.
- The reference recognizes firmware images with jump indices 0x5399, 0x55D6
  and 0x55D8. The UB320-i capture independently establishes 0x55DC for its
  recovered image. Do not substitute a PX3 firmware index or image.
- The PX3 implementation uses a different set of bridge I2C operations
  (including 0x0D/0x0E/0x19), an extended GPIO request 0x10, and a guarded
  card-register write mechanism. The KWorld UB320-i Windows driver/capture
  instead establishes the request families currently modeled here. Do not
  import those PX3 request encodings or its tuner/demodulator assumptions.
- The PX3 board is documented with a TC90522 demodulator and NM120/TDA20142
  tuner components. Those components have not been identified on the UB320-i
  and must not be assumed to match.

This comparison is documentation only. No source code or firmware was copied
from the reference project, and it causes no hardware I/O or driver behavior
change. The reference project is licensed Apache-2.0 OR GPL-2.0-or-later;
the UB320-i implementation continues to rely on its own KWorld binary
analysis, captures and tests for device-specific behavior.

Reference material:
- ASV5211 bridge implementation:
  https://github.com/Till0196/coax/blob/v0.1.5/internal/coaxd/usb/bridge/asv5211/asv5211.go
- PLEX PX3 board description:
  https://github.com/Till0196/coax/tree/v0.1.5/internal/coaxd/usb/board/px3
- Package documentation:
  https://pkg.go.dev/github.com/Till0196/coax/internal/coaxd/usb/bridge/asv5211


A second historical comparison is the
[dvb-usb-mtvhd Linux driver](https://github.com/dtebbs/dvb-usb-mtvhd), which
also contains an ASV5211 cold-loader implementation. Its Windows-loader
variant uses the same four non-contiguous upload ranges (0x0000/0x0C00,
0x2000/0x0400, 0x2800/0x1000, 0x3800/0x0800), independently corroborating
the segment layout. However, that driver's accepted firmware indices are
0x4D66 and 0x5121, not the UB320-i capture's 0x55DC. It targets SKNET
MonsterTV devices with different tuner/demodulator and encryption hardware.
This is further evidence that the transfer layout is shared across ASV5211
bootloaders while the image and jump index remain build/device-specific; it
does not justify changing the UB320-i firmware or its captured index.

Reference:
- https://github.com/dtebbs/dvb-usb-mtvhd/blob/master/asv5211.c
- https://github.com/dtebbs/dvb-usb-mtvhd/blob/master/mtvhd-v1.c


## Optional read-only capability diagnostic

The warm-device probe has a second opt-in diagnostic,
`readonly_capability_probe=1`. It repeats the captured type-`0x11`
capability read (vendor-IN request `0x02`, encoded address `0x5A`,
register `0x09`) up to the vendor's ten-attempt limit. It reports the
two-byte status/value response and distinguishes a complete response with
unsupported status from a USB transport failure.

The observed UB320-i capture returns `00 11` on every attempt. A status
byte other than `01` is therefore reported as an unsupported capability
result, not as a failed USB transfer. The diagnostic is read-only: it does
not send GPIO, I2C-write, tuner, bridge, filter or stream commands. It is
disabled by default and independent of `enable_startup`.

To run it together with the already validated EEPROM check:

```bash
sudo modprobe -r ub320i_fw
sudo modprobe ub320i_fw readonly_config_probe=1 readonly_capability_probe=1
sudo dmesg -w
```

For the captured response, expect a message similar to:

```text
read-only capability probe: unsupported status=00 value=11 attempts=10 (complete USB responses)
```

Do not enable `enable_startup` for this test.

## Diagnostic tune/lock control (`enable_debug_tune=1`)

Off by default. Intended for the first hardware tuning experiment: it needs
neither an AP key nor a session, and it never starts a stream.

```sh
modprobe dvb_core
insmod kernel/ub320i_fw.ko enable_startup=1 enable_debug_tune=1
cat /sys/bus/usb/drivers/ub320i_fw/<intf>/state     # wait for startup=complete
echo 22 > /sys/bus/usb/drivers/ub320i_fw/<intf>/tune   # UHF channel 13-68
cat /sys/bus/usb/drivers/ub320i_fw/<intf>/tune
```

Writing a channel issues only the vendor tuner register writes (`0xC0:05/06/07`
behind the `0xEE:02` gate), the `EE:01=02` apply write, and then polls
`EE:32` for up to 20 x 100 ms. The result shows the raw status byte and
`lock=yes` only when `(EE:32 & 0x0A) == 0x0A`; the individual bits are not
understood. `lock=no` is a finding, not an error. The control is root-only,
requires completed startup, and returns `-EBUSY` while a DVB adapter is
registered. It does not send request `0x13`, `0x06`/`0x07`, filter, or GPIO
commands. Interpreting the result needs a real ISDB-T signal on the antenna
input; it validates nothing about decryption or the TS stream.

## PAT synthesis

The chip never sends a PAT (PID 0); only the PMT on the fixed one-seg PID
`0x1fc8` arrives. The driver learns the program number from the PMT (single
packet, CRC32 verified) and injects a one-program PAT into the demux about every
25 forwarded packets, so `dvbv5-scan`, `dvbv5-zap`, ffmpeg and tvheadend can find
the service on their own. Injected packets are not counted by the oracles;
`stream_stats` shows `pmt_seen` and `pat_injected`.

## Autostart (systemd + udev)

```sh
sudo make install-service          # module, service, udev rule, modprobe options
sudo install -D -m 0600 /path/to/ap-key.bin /etc/ub320i/ap-key.bin
# optional: if the file is absent a random 16-byte key is generated
```

When the warm tuner (`1b80:b320`) appears, udev starts `ub320i-dvb.service`, which
runs `ub320i-dvb-up`: it waits for the module's startup to finish, provisions the
key into a private session keyring, then writes `load`, `prepare` and `register`
(all steps are idempotent), and stays alive until the device goes away. It never
starts the stream; the first demux feed does.

`make install-service` also installs the userspace tools `ub320i_capture` (records a playable TS) and `ub320i_dvr_probe` into `/usr/local/bin` (`make install-tools` alone rebuilds them). Anything built in `/tmp` is gone after a reboot.

The module options live in `/etc/modprobe.d/ub320i.conf`
(`enable_startup=1 enable_dvb=1`). Check with `systemctl status ub320i-dvb` and
`journalctl -u ub320i-dvb`.

Verification status: the script logic is covered by `tests/test_ub320i_dvb_up.sh`
(fake sysfs). On hardware (Ubuntu 24.04 VM, USB passthrough) the service brought
the adapter up from a cold boot with nothing done by hand, recorded valid TS, and
did the same with a freshly generated random AP key (156/156 PSI CRCs valid, no
rejected packets): the chip never checks the AP key, only the values derived from
it, so no vendor-derived key is needed.
