# DVB frontend integration boundary

The frontend helper in `kernel/ub320i_dvb_frontend.h` uses the public DVB-core
API from `include/media/dvb_frontend.h` and `include/media/dvbdev.h`. It
provides:

- One `SYS_ISDBT` frontend with the recovered 473–803 MHz, 6 MHz channel
  table and ±1 MHz frequency tolerance.
- `set_frontend` using the exact tuner selector sequence, including the
  final `0xEE:0x01 = 0x02` apply write.
- `read_status` reporting only `FE_HAS_LOCK` from the recovered combined
  status predicate. It does not infer signal/carrier/Viterbi/sync flags.
- `read_signal_strength` mapping the Windows driver's 0–100-scale value to
  the DVB 16-bit relative strength range.
- A hardware-tune callback that uses a 100 ms software status-poll interval
  converted with `msecs_to_jiffies()` (the DVB callback delay is in jiffies).

## Why public DVB core rather than DVB-USB v2

The DVB-USB v2 implementation in Linux 6.8 keeps its driver header under
`drivers/media/usb/dvb-usb-v2/dvb_usb.h`, rather than the public installed
`include/media` API. Its generic bulk completion path calls the stream
consumer directly from the URB completion handler and immediately resubmits
the URB. The UB320-i stream path needs submission-order restoration and a
process-context drain before framing/decryption/TS delivery.

The out-of-tree driver therefore uses its own ordered USB bulk adapter and
the public DVB-core frontend/demux APIs. This avoids depending on an internal
DVB-USB v2 header and preserves the existing worker-based stream design.

## Safety and remaining work

`ub320i_dvb_frontend_register()` is compile-checked but is not called from
probe. It performs no USB I/O itself; the caller must first complete the
device-specific startup sequence and provide a live transport context.
Subsequent userspace tune/status requests invoke the callbacks and do issue
the corresponding tuner writes or status reads.

The DVB adapter/demux registration and feed lifecycle are not implemented
yet. The frontend helper does not initialize GPIO, send the device-side
stream start/stop requests, program PID filters, or prove live reception.
