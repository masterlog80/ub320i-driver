# Payload scrambling is a one-byte XOR, not AES (type-0x11, capability-false branch)

Status: established from the committed capture and one hardware run. The
relationship between the XOR byte and the session parameters is an inference
from one capture and one session; the on-device PSI CRC oracle (see below)
exists to confirm or refute it on every run.

## What the data shows

### Windows capture (`capture/ub320i-full-session.pcapng`, warm device)
Raw bulk-IN records (sync byte `0xC7`, 188 bytes) with bytes 4..187 XORed by
`0x39` decode to valid MPEG-TS:

| Check | Result |
| --- | --- |
| PSI sections on PIDs 0x1FC8 (PMT), 0x0010 (NIT), 0x0011 (SDT), 0x0014 (TOT), 0x0024 (BIT), 0x0027 (EIT), single-packet sections | 439 / 439 CRC32 valid |
| Same sections with the key off by one bit | 0 valid |
| PES starts, video PID 0x0281 / audio PID 0x0283 | `00 00 01 E0` / `00 00 01 C0`, always |
| Adaptation-only packets (`afc == 2`) | 218 / 226 decode to adaptation_length 183 (the rest sit at record boundaries); PCR flag `0x10` in 219 |
| Record tails (PSI stuffing) | `0xFF` after XOR |

The TS header bytes 1..3 (PID, flags, continuity counter) are **not** scrambled.
Adaptation fields and payloads are, from byte 4 on.

`tests/test_ub320i_capture_xor.py` pins this over the whole capture and
`tests/test_ub320i_xor_capture.c` over real raw records.

### The key byte
In the capture, the 20 `0x13` writes are 16 slots (low byte `0x00, 0x02, ...,
0x1E`) followed by four repeats of the last one: `... 3B0E 391E 391E 391E 391E
391E`. The XOR key `0x39` equals the value written to the last slot (`0x1E`).

### Hardware (Ubuntu 6.8 VM, this driver, its own random session)
With the arm step in place the chip streams a real one-seg service: PIDs
0x0010, 0x0011, 0x0014, 0x0024, 0x0027, 0x0028, 0x0001, 0x1FC8 and the main
video/audio PIDs. The AES transform left payloads unreadable: an accepted audio
payload-start packet began `a4 a4 a5 91`, which is `00 00 01` XOR `0xA4`. So
this session's key byte was `0xA4`, different from the capture's `0x39`.

## Implementation
- New transform mode `UB320I_STREAM_TRANSFORM_TYPE11_XOR`: normalize the sync
  byte (`C7 -> 47`), leave bytes 1..3, XOR bytes 4..187 with the key.
- The key is `session.parameter_high[15]`, the value the driver itself writes to
  the last `0x13` slot. The existing AES-based derivation still produces the 16
  parameter values; only the stream decode changed.
- Capability-false mode selection now returns XOR. The AES transform is kept
  (the KAT module uses it) but is not selected.

## Verifying on hardware
`stream_stats` has `psi_sections`, `psi_crc_ok`, `psi_crc_bad`: CRC32 of every
single-packet PSI section on the fixed PIDs after decoding. A correct key gives
`psi_crc_bad == 0` and a growing `psi_crc_ok`. If the inferred key relationship
is wrong, `psi_crc_ok` stays 0 while `pat`/PID counters still look plausible,
and the fallback is to derive the key from the stream itself (the first PSI
payload-start packet has `pointer_field == 0`, so raw byte 4 *is* the key).

## The AP key does not matter to the chip
A freshly generated random 16-byte AP key (`head -c 16 /dev/urandom`) produced the
same result as the vendor-derived candidate on hardware: 156/156 PSI sections
CRC-valid, 0 rejected packets, full video/audio/PMT recording. The chip only ever
sees the 16 derived parameter values (it has no way to check the AP key), and the
XOR key is the last of them, so the key file is just a random seed.

## Other observations
- The chip's output has **no PAT** (PID 0) in the capture or on hardware; the
  one-seg PMT is on its fixed PID 0x1FC8. Without a PAT, `dvbv5-scan` cannot find
  services by itself, so both drivers learn the program number from the PMT and
  synthesize a PAT (kernel: `kernel/ub320i_ts_pat.h`; userspace: `ub320i/ts.py`).
  With that, `dvbv5-scan` finds the service on hardware.
- This supersedes the earlier assumption that this branch decrypts with AES.
