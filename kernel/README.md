false predicate changes state to 4. Other states enter common active-channel
handling. The predicate's meaning is unknown.

`ub320i_callback_recovery.h` models those branch decisions only. It also
computes the state-1 returned length from bytes `+0x40B/+0x40C`, including the
three-byte addition and `0xB7`/caller-length caps, and evaluates the channel-zero
predicate from a successful read plus mask `0x0A`. These are pure helpers; the predicate's bit meanings remain unknown. The
transport-backed `ub320i_transport_callback_predicate()` now performs the
channel-zero request-`0x02` read at encoded address `0xEE`, register `0x32`,
using the ten-attempt/10-ms retry helper, then applies the pure mask test.
It returns false for nonzero channels and has no production caller.
`ub320i_callback_buffer.h` now provides a bounds-checked copy helper for the
state-1 source slice and exact four-byte overlay. It requires destination
capacity of at least `max(copied_length, 5)` and sufficient source capacity.
It uses `memmove()`, so overlapping source/destination ranges are supported.
Host tests verify overlapping copies and that failed bounds checks leave both
destination and returned length unchanged. This
helper is also dormant and has no live callback caller.

`ub320i_callback_executor.h` now models the subsequent active-channel
recovery sequence through injected synchronous callbacks:

1. Send channel stop request `0x07`.
2. Release the old reader and wait for all host work/URBs to quiesce.
3. Issue filter reset request `0x09` with the caller-supplied mode.
4. Restore that channel's saved 65-byte bridge image through the generic
   three-byte-chunk writer.