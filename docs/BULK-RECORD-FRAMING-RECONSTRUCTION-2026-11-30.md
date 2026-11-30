# UB320-i bulk device-record framing reconstruction (2026-11-30)

## Scope and source

This analysis uses the checked-in capture
`capture/ub320i-full-session.pcapng`. It reconstructs the byte stream from
USBPcap bulk-IN completion records and verifies the 188-byte vendor framing.
It does not send USB requests or use the physical tuner.

USBPcap's packed base header uses a two-byte `headerLen`, followed by the
IRP ID, USBD status, URB function, direction/info byte, bus, device address,
endpoint, transfer type and data length. The transfer-specific header length
marks the start of the captured payload. See the
[USBPcap capture-format specification](https://desowin.org/usbpcap/captureformat.html).

## USB bulk extraction

The capture contains the warm tuner at bus 1, device address 8. The stream is
read from endpoint `0x81` (bulk IN). The extraction test selects USBPcap
completion records where:

- transfer type is bulk (`3`);
- `info & 1` indicates the PDO-to-FDO completion direction;
- bus is `1`, device address is `8`, and endpoint is `0x81`;
- `dataLength` is non-zero.

The recorded stream contains 866 non-empty completion payloads:

| Completion status | Payload count | Payload size | Bytes |
|---|---:|---:|---:|
| `0x00000000` | 865 | 4096 | 3,543,040 |
| `0xC0010000` | 1 | 2048 | 2,048 |
| **Total** | **866** | | **3,545,088** |

The final 2 KiB completion is marked cancelled by USBPcap/USBD status, but
the capture still records a non-empty 2,048-byte payload. The extraction test
includes it and reports the status separately; it does not silently discard
captured bytes merely because the URB status is non-zero. Seven additional
cancelled completion records have zero payload and do not contribute bytes.

The records are concatenated in capture order. The Python regression script
uses only the standard library to parse the pcapng and USBPcap headers, then
feeds the reconstructed byte stream to the C framer test harness.

## 188-byte device-record alignment

The byte stream uses a vendor record marker `0xC7` at the beginning of each
188-byte device record. This is not the MPEG-TS sync byte `0x47`. The first
seven bytes are a vendor header preserved by the type-0x11 AES transform;
therefore these 188-byte units are referred to as *device records* rather
than MPEG-TS packets.

The capture contains the following layout:

1. 12,606 complete 188-byte records start at offsets `0 + 188*n`.
2. At raw offset `2,369,928`, the next 16 bytes are an exact duplicate of
   the preceding record's final 16 bytes.
3. The next record starts at offset `2,369,944`; the `0xC7` markers then
   resume at 188-byte intervals.
4. There are another 6,250 complete records after the duplicated block.
5. A final incomplete record begins at offset `3,544,944`; only 144 bytes
   remain before the end of the captured stream.

The byte accounting is exact:

`18,856 * 188 = 3,544,928` bytes in complete records, plus the duplicated
16-byte tail block and the 144-byte incomplete ending, totals 3,545,088 bytes.

The duplicated bytes at offsets `2,369,912..2,369,927` and
`2,369,928..2,369,943` compare byte-for-byte equal. The cause of this single
duplicate is not established by the capture alone; it may be a Windows-side
buffer/URB artefact or a device/driver stream duplication. The framing layer
only removes it when all 16 bytes exactly match the preceding record's tail
and the following byte is a new `0xC7` marker. It does not skip arbitrary
16-byte gaps.

The final 144 bytes are not a complete record and are discarded when the
stream is finished. In particular, the framer never pads or fabricates a
complete 188-byte record from a truncated tail.

## Framer implementation

`kernel/ub320i_bulk_framer.h` provides an incremental, allocation-free
framer suitable for feeding arbitrary USB completion chunks:

- It searches for three `0xC7` markers exactly 188 bytes apart before
  declaring initial synchronization.
- It keeps incomplete bytes across calls, so a record may span URBs.
- It emits complete 188-byte device records to a synchronous callback.
- It recognizes the observed duplicate-tail pattern only when the 16 bytes
  match the previous record's tail and are followed by the next record marker.
- It returns to marker-based resynchronization if the expected boundary is
  neither a record marker nor the exact duplicate-tail pattern.
- `ub320i_bulk_framer_finish()` drops an incomplete final fragment rather
  than emitting it as a full record.

The helper is deliberately separate from the AES record transform and has not
been connected to the kernel USB bulk URB path. The sync marker and 188-byte
framing are established from this capture; the meaning of all six bytes after
the `0xC7` marker is not yet fully decoded.

## Regression tests

`make -C tests clean test` now runs:

- synthetic tests for sync acquisition, irregular chunk boundaries,
  duplicate-tail recognition, incomplete-tail discard and invalid arguments;
- a capture-backed test that parses the checked-in pcapng, reassembles the
  866 bulk completion payloads, and pipes the result through the actual C
  framer implementation.

The capture-backed test expects exactly 18,856 complete records, one duplicate
16-byte tail block and 144 trailing incomplete bytes. This confirms the
framer against the supplied capture, not against a new live Linux USB stream.

## Safety and next steps

No USB control or bulk transfers were sent during this work. The code does not
change `ub320i_fw.c`, startup requests, bridge/tuner programming, or
`enable_startup`. Keep `enable_startup=false`; GPIO pin mapping and
electrical polarity remain unresolved.

Next integration work is to connect the framer to a Linux bulk-URB completion
path, pass emitted records through the type-0x11 AES transform using a
session-derived context, and inspect the resulting record format. Do not call
the result MPEG-TS until byte-level checks establish the `0x47` sync and
valid PAT/PMT, continuity counters and service PIDs.
