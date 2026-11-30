# DVB adapter and demux composition

`kernel/ub320i_dvb_core.h` uses the public Linux DVB-core API to compose:

- `dvb_register_adapter()` / `dvb_unregister_adapter()`
- `dvb_dmx_init()` / `dvb_dmx_release()`
- `dvb_dmxdev_init()` / `dvb_dmxdev_release()`
- The UB320-i ISDB-T frontend helper
- The dormant USB-to-TS stream runtime

The runtime's TS sink callback forwards one validated 188-byte packet at a
time through `dvb_dmx_swfilter_packets()` into the DVB software demux.

## Feed lifecycle boundary

The demux has 32 feed slots and 32 filter slots, matching the Windows driver's
confirmed maximum of 32 PID-list entries. Its `start_feed` and `stop_feed`
callbacks are supplied by the caller as function pointers. The core wrapper
serializes them with a mutex and passes the original
`struct dvb_demux_feed`, including PID and feed type.

The callbacks are mandatory. They must implement the hardware-specific PID
table and device-side stream-control sequence, including correct ordering
between host URB submission and the KWorld channel-start request. That
hardware implementation is not present yet; the core layer deliberately does
not guess it.

## Registration and teardown

`ub320i_dvb_core_register()` initializes the adapter, demux, runtime and
frontend before publishing the demux/dvr devices. It does not send USB control
requests or submit URBs. The function is not called from probe.

On teardown, the frontend is unregistered first to stop tune/status polling;
then dmxdev is released so active feeds can invoke the supplied stop callback;
the stream runtime is destroyed; the demux is released; and the adapter is
unregistered.

## Validation boundary

The helper is compile-checked against the target Linux 6.8 DVB-core headers
and symbols. It is not yet wired into the USB driver's probe/disconnect path.
No hardware feed callbacks, PID programming, device stream start/stop,
live TS reception, or channel tuning validation are claimed.
