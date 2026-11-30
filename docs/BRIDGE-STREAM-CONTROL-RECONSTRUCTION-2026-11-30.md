# UB320-i bridge-register and stream-control reconstruction (2026-11-30)

## Scope

This note reconstructs the bridge-register request helpers and stream-resource lifecycle from the original KWorld x64 driver and the 2026-11-29 USBPcap session. It is offline analysis only. It does not add kernel code or authorize any new USB transaction.

The current Linux module remains limited to firmware upload and a read-only warm-chip identification request. It does not configure bridge registers, start/stop the stream path, tune, decrypt or register DVB.

## 1. Bridge-register access: requests 0x04 and 0x05

Both are vendor-IN control transfers through the common helper at VA `0x10FC0`. Here, USB IN describes the control data stage; writes to bridge registers are encoded in the setup packet.

### Request 0x04: read

The helper at VA `0x118B8` builds request `0x04`:

- `bmRequestType=0xC0`;
- `wValue` low byte = bridge register selector;
- `wValue` high byte = zero;
- `wIndex=0`;
- `wLength=read length+1`;
- returned bytes are copied after the first response/status byte.

The capture reads register `0x40` (`wValue=0x0040`, `wIndex=0`, `wLength=2`). It returns:

| JST observation | Response |
|---|---|
| 17:54:08.043 | `01 04` |
| 17:54:10.298 | `01 04` |
| 17:54:10.842–10.982 | `01 07` |
| 17:54:11.139–17:55:04.367 | `01 07` then `01 0F` |

The leading `0x01` is the helper's status byte. The second byte is the bridge register value. The underlying functional meaning of register `0x40` is not known.

### Request 0x05: write

The helper at VA `0x11990` builds request `0x05`:

- `bmRequestType=0xC0`;
- `wValue` low byte = register selector;
- `wValue` high byte = first write-data byte;
- subsequent write bytes are copied low-byte-first into `wIndex`;
- `wLength=data length+1`;
- the device returns a status-prefixed response.

For the captured device index zero, the register selector is used directly. A nonzero device index causes bit 7 of the register selector to be set; that alternate encoding is not present in this capture.

The multi-register helper at VA `0x15BD8` divides larger writes into chunks of at most three bytes and advances the register selector by the actual size of the preceding chunk. It can optionally skip chunks whose bytes are all zero.

### Observed bridge-register writes

The capture contains:

| Request setup | Decoded operation | Response | Count |
|---|---|---|---:|
| `wValue=0x0740, wIndex=0, wLength=2` | register `0x40` = `0x07` | `01 07` | 4 |
| `wValue=0x0F40, wIndex=0, wLength=2` | register `0x40` = `0x0F` | `01 0F` | 4 |
| `wValue=0x1F41, wIndex=0x00FF, wLength=3` | register `0x41` = `1F FF` | `01 1F FF` | 7 |
| `wValue=0x1F43, wIndex=0x00FF, wLength=3` | register `0x43` = `1F FF` | `01 1F FF` | 7 |

The register `0x40` helper at VA `0x161D4` reads the current value, clears bits 0–1, optionally sets both bits, then writes the result. The companion helper at VA `0x15CEC` can set or clear bit 2; when it performs a read/modify/write, it also issues request `0x09` with the device-index and flag encoded in `wValue`.

A separate routine at VA `0x1643C` writes `1F FF` to registers `0x41` and `0x43`. It retries a failed helper call rather than proceeding after a failed write.

The bit manipulation and setup fields are directly established by disassembly. The semantic names of registers `0x40`, `0x41`, and `0x43` are **not** established. In particular, `1F FF` should be retained as a raw value rather than named as a buffer size, PID filter or endpoint watermark without further evidence.

## 2. Stream-resource lifecycle: requests 0x06 and 0x07

The helpers at VAs `0x112A4` and `0x11304` construct vendor-IN commands `0x06` and `0x07`, respectively. Both use a one-byte control data stage, `wIndex=0`, and place the device-index argument in the low byte of `wValue`. The observed index-zero requests therefore have `wValue=0`, `wLength=1`, and response `01`.

### Request 0x06 is issued after stream resources are prepared

The helper at VA `0x16268` first invokes the stream-resource allocator at VA `0x123C4` with parameters for eight entries and a `0xFA0`-byte transfer size. Only after successful allocation does it call request `0x06`. If the command fails, it invokes the matching cleanup helper at VA `0x125F0`.

The supplied capture contains one request `0x06` at 17:54:11.139 JST, after the bridge-register setup sequence. This strongly supports interpreting request `0x06` as the device-side start/enable action for the prepared acquisition path.

### Request 0x07 precedes stream-resource cleanup

The command helper is called by the teardown routine at VA `0x17698` immediately before the resource cleanup helper at VA `0x125F0`. It is also called at the beginning of the reconfiguration routine at VA `0x17758`, before the old stream resources are released and rebuilt. A further call site at VA `0x17B1B` issues request `0x07` before cleanup in a queue/error handling path.

The capture contains three `0x07` submissions at 17:55:30.648, 17:55:31.117 and 17:55:31.134 JST, each returning `01`. Three request `0x13` operations with value `0x00FF` are interleaved in this shutdown/cleanup cluster.

This strongly supports interpreting request `0x07` as stop/disable for the stream-acquisition path. It does not prove that the USB device's endpoint is halted by this command or reveal whether it flushes a device-side FIFO, clears an internal pipe or merely gates a DMA engine.

### Bulk data observation

The same capture contains 3,545,088 bytes of bulk-IN data on endpoint `0x81`; endpoint `0x82` is unused. The control requests `0x06`/`0x07` are associated with software stream-resource lifecycle and the observed bulk path, but the exact mapping from bridge registers to endpoint framing, PID filtering and the encrypted stream is still unresolved.

## 3. Related controls that remain unnamed

- Request `0x09`: vendor-IN, `wValue=(flag << 8) | device_index`, `wIndex=0`, one-byte response. The capture shows nine successful replies `01`, commonly adjacent to register `0x40` state changes. It is called by the register-40 read/modify/write helpers. Its device-side meaning is not yet established.
- Request `0x0A`: vendor-IN with zero setup values and one-byte response. The high-level caller stores the returned byte as state, but the protocol meaning is unknown.
- Request `0x12`: vendor-IN with zero setup values and one-byte response. The type-0x11 initialization path issues it after the `0x0A` query; its response is `01`. No more specific semantic name is justified yet.
- Request `0x13`: ASICEN initialization/control request used for the known initialization parameter sequence and other later values. The `0x00FF` calls occur with request `0x07` during shutdown; their role is not inferred here.

## 4. What can be implemented next

The field encodings for `0x04`/`0x05` and the call ordering around `0x06`/`0x07` are now sufficiently reconstructed for code review and helper design. However, **do not yet enable the bridge configuration or stream lifecycle in the Linux probe path**.

Before a first hardware operation, review the complete ordering across:
- chip identity and the GPIO sequence;
- ASICEN `0x13` initialization;
- I²C gate and tuner initialization;
- bridge register `0x40` read/modify/write and `0x41`/`0x43` writes;
- request `0x09`/`0x0A`/`0x12` checks;
- stream queue preparation, request `0x06`, endpoint `0x81` reading, and request `0x07` teardown.

No kernel code changes and no USB commands were made to prepare this document.

## References

- [KWorld Windows driver static analysis](WINDOWS-DRIVER-STATIC-ANALYSIS-2026-11-29.md), especially helpers at `0x118B8`, `0x11990`, `0x15BD8`, `0x15CEC`, `0x161D4`, `0x1643C`, `0x16268`, `0x17698`, `0x17758`, and `0x17B1B`.
- [UB320-i protocol status](PROTOCOL-STATUS.md).
- [I²C gate and tuner-write reconstruction](I2C-GATE-TUNER-WRITE-RECONSTRUCTION-2026-11-30.md).
