# UB320-i type-0x11 device-record AES transform reconstruction (2026-11-30)

## Evidence and scope

This note reconstructs the per-record transform from the supplied x64
`KWORLD_UB320i.sys` by static disassembly. The EXE/DLL/SYS files were not
executed. The transform has been implemented as a pure helper in
`kernel/ub320i_stream.h`; host tests exercise its byte layout and the
CPU-only `ub320i_crypto_kat.ko` checks a synthetic known-answer packet.

No USB bulk endpoint, URB, DVB demux or frontend path is integrated yet. The
synthetic test is not a validation of real tuner output or MPEG-TS contents. The raw capture begins each record with the vendor marker `0xC7`, not the MPEG-TS sync byte `0x47`; the 188-byte unit is therefore called a device record here, not a TS packet.

## Vendor routine and arguments

The record routine begins at x64 VA `0x19AE4`. Its caller supplies:

- the device extension (RCX);
- the current source record buffer (RDX);
- a record count (R8D);
- the destination buffer (R9).

It processes `record_count` consecutive 188-byte device records. The source and
destination advance by `0xBC` (188) bytes per record. The vendor routine
supports separate source/destination buffers and an in-place arrangement.

The routine checks a device-extension state byte at `+0x4736A`. When that
byte equals `1`, it copies each 188-byte device record without applying AES. In the
other branch, it performs the transform described below. The captured type
0x11 data path follows the AES branch; the meaning and lifecycle of the
passthrough state byte should remain separately tracked rather than inferred
from the byte value alone.

## Exact 188-byte transform

For each record, let `src` and `dst` point to the first byte of one 188-byte device record.

1. Copy `src[0..6]` unchanged to `dst[0..6]`.
2. Process 12 blocks, indexed `i = 0..11`, at byte offset
   `offset = 7 + 15*i`.
3. For `i = 0`, the 16-byte AES input is `src[offset..offset+15]`.
4. For `i > 0`, AES input byte 0 is `dst[offset]`, which is the final
   output byte of the preceding block. AES input bytes 1..15 are
   `src[offset+1..offset+15]`.
5. AES-encrypt the 16-byte input and write all 16 output bytes at
   `dst[offset..offset+15]`.

The AES context pointer used by the caller is device-extension
`+0x46ED4`. The wrapper at VA `0x1BFC8` dispatches by its context mode byte:
mode 0 calls VA `0x1B72C`, whose lookup tables are the forward AES
encryption tables; mode 1 calls VA `0x1BAD4`, the inverse/decryption path.
The captured type-0x11 path uses the mode-0 context and forward AES.

Because the stride is 15 while each AES output is 16 bytes, each new block
starts on the prior block's last output byte. That byte is consumed as the
next block's first input and then overwritten by the new block's first output.
Only bytes 0..14 of blocks 0..10 remain in their original positions; the
last block's full 16 bytes (ending at record byte 187) remain. Twelve blocks
cover the complete suffix from record byte 7 through byte 187.

The source tail is always read from the original device-record buffer. This is why
the helper constructs a complete 16-byte input block before writing its
output. Exact in-place processing is safe: after a block is written, the next
block reads its 15 new source bytes strictly after the previous block's
written range.

## AES key/context connection

The context initializer at VA `0x18AD0` constructs the 16-byte mixed seed
from the final AES-128 round keys of three 16-byte inputs:

1. the AP-key value selected by the property-ID-9 validator;
2. the PC/session key passed in property ID 9;
3. the device-information block assembled from the device subcontext plus
   `EF 00 EE FB`.

The three final round keys are added bytewise modulo 256. The mixed seed is
then used as the AES-128 key for the mode-0 record context stored at device
extension `+0x46ED4`. Linux `aes_expandkey()` and `aes_encrypt()` provide
the matching AES-128 key schedule and forward block operation.

The kernel helper `ub320i_crypto_init_type11_packet_aes()` now implements the
complete input-to-context chain: it accepts the selected AP key, a
caller-supplied 16-byte session key and the 16-byte device-information block;
derives the mixed seed; expands that seed into a Linux `crypto_aes_ctx`; and
optionally returns the bit-reversed seed bytes used as the type-0x11
request-`0x13` high-byte vector. The helper deliberately does not generate or
persist a session key, select an AP-key profile, or perform USB operations.
Those remain responsibilities of a future device-session owner.

The dynamic type-0x11 request-`0x13` high bytes are computed separately as
the 8-bit reversal of each mixed-seed byte. The low bytes use the fixed
bit-reversal-derived index sequence. The existing helpers expose these
operations without storing host-specific identifiers or a fixed captured
high-byte vector.

See [PC-key derivation and Linux session-key assessment](PC-KEY-DERIVATION-AND-LINUX-SESSION-DESIGN-2026-11-30.md)
for the property-ID-9 inputs and why a fresh 16-byte per-device-session key
is a plausible Linux replacement. That proposal still needs a real device
stream test.

## Relationship to bulk framing

The 188-byte device records are carried inside variable-sized USB bulk
completions. The capture-backed framing and reassembly evidence is documented
in [bulk device-record framing reconstruction](BULK-RECORD-FRAMING-RECONSTRUCTION-2026-11-30.md).
Framing is a separate stage: the `0xC7` record marker is not MPEG-TS sync
`0x47`, and a successful AES record transform does not itself prove that a
valid MPEG-TS packet has been produced.

## Software test coverage

- `tests/test_ub320i_stream.c` uses a mock block-encrypt callback to check
  record header preservation, all 12 block offsets, one-byte chaining,
  multi-record advancement, exact in-place processing, invalid inputs.
- `ub320i_crypto_kat.ko` uses Linux AES-128 on a deterministic synthetic
  188-byte device record. Its expected output was computed independently using
  AES-128-ECB blocks with the same explicit one-byte chaining rule. The KAT
  compares the entire 188-byte result.

The CPU-only KAT also checks the synthetic AP/session/device input
chain through mixed-seed calculation, packet-context expansion and the full
188-byte record transform. These tests validate the software transformation
and Linux AES implementation against deterministic inputs. They do not prove
that the proposed random Linux session key works with the hardware, that the
device parameters and host context are initialized in a matching live session,
or that the output is a valid MPEG-TS stream.

## Safety boundary

The change does not alter `ub320i_fw.c`, the USB probe, startup requests,
`enable_startup`, bridge/pipe initialization, tuner I2C writes or bulk
endpoint handling. Keep `enable_startup=false`. GPIO pin roles, electrical
polarity and reset function remain unresolved. Do not treat a passing synthetic
record KAT as authorization to run the reconstructed GPIO sequence.


## Captured host-transform bypass state

The Windows capture does not exercise the AES branch described above. A separate
read-only vendor request `C0 09 00 01 00 00 01 00` (request `0x09`,
`wValue=0x0100`, one-byte response) is issued nine times and returns `0x01`
each time. The caller's disassembly maps a nonzero final result to extension
marker `+0x4736A=1`. The record routine at VA `0x19AE4` checks that marker:
exactly `1` copies the 188-byte record unchanged; any other value enters the
twelve-block AES path. The capture therefore confirms the **copy branch**, not
host-side AES. This request is distinct from the zero-length `0x09/wValue=1`
command.

The raw copied records retain their `0xC7` first byte. Their subsequent
normalization/decapsulation before the Windows BDA output pin is not yet
identified. Do not feed these copied records to the provisional MPEG-TS sink
or register the DVB frontend based only on the host-AES transform model.
The Linux read-only query helper is intentionally dormant and is not called
from USB probe.
