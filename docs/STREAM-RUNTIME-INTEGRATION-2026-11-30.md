# Stream runtime integration

The dormant stream components are now composed by
`kernel/ub320i_stream_runtime.h` into one host-side chain:

```
bulk-IN URBs (endpoint 0x81)
    -> submission-sequence reorder/drain worker
    -> 0xC7/188-byte vendor-record framer
    -> type-0x11 AES transform
    -> 188-byte MPEG-TS parser and per-PID monitor
    -> caller-owned synchronous consumer
```

The callback types are wired directly:

- `ub320i_bulk_urb` calls `ub320i_crypto_pipeline_urb_data()`.
- `ub320i_crypto_pipeline` calls `ub320i_ts_sink_record()`.
- `ub320i_ts_sink` validates and accounts each packet before calling the
  consumer supplied by the eventual DVB integration.

## Lifecycle

1. `ub320i_stream_runtime_init()` verifies the warm USB VID:PID through the
   existing session initializer, generates ephemeral session state, binds the
   consumer, and initializes the endpoint-0x81 adapter. It sends no USB
   control request and submits no URB.
2. `ub320i_stream_runtime_start_reader()` resets framing and TS accounting,
   then submits host-side bulk-IN URBs. It does not send KWorld request 0x06.
3. `ub320i_stream_runtime_stop_reader()` prevents re-arming, kills the host
   URBs, waits for the ordered drain worker, and discards an incomplete final
   vendor record. It does not send KWorld request 0x07.
4. `ub320i_stream_runtime_destroy()` tears down the USB adapter before wiping
   the framer, TS sink and ephemeral AES session.

The consumer context is borrowed and must outlive the runtime. The consumer
runs synchronously in the ordered worker's process context and must consume or
copy each 188-byte packet before returning. TS parser failures are counted and
dropped by the sink; a framing or AES error is returned to the URB adapter and
stops further re-submission.

## Validation boundary

This is a compile-checked integration seam, not an activated driver path.
Neither the runtime nor its start/stop methods are called from probe or
disconnect. Device-side initialization, request 0x06/0x07, PID-filter
programming, frontend registration and live MPEG-TS validation remain
separate outstanding steps. The random-session-key derivation and transformed
TS output have not yet been validated against a live UB320-i stream.
