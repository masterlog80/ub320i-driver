/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_DVB_CORE_H
#define UB320I_DVB_CORE_H

/*
 * Public DVB-core adapter/demux composition.
 *
 * Feed start/stop operations are injected by the caller and remain
 * device-specific. feed_start must return success only after the stream is
 * fully active; on any partial/ambiguous failure it must unwind or retain
 * retryable ownership and report failure. feed_stop must always quiesce the
 * host reader before returning, even if the device-channel stop fails. Linux
 * 6.8 dmxdev feed-stop paths do not propagate stop_filtering() errors through
 * final dmxdev release, so the callback's error is not a teardown veto. The
 * owner must retain failed device-stop state and retry it outside demux
 * teardown; host-reader quiescence must not depend on that retry. Registration
 * requires explicit AP/PC
 * session inputs and validated device configuration; no helper silently
 * selects the provisional default AP key. A shared control mutex serializes
 * each complete feed operation with frontend tuning/status transactions;
 * callbacks run with this mutex held and must not acquire it recursively.
 */
#ifdef __KERNEL__
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/usb.h>
#include <linux/types.h>
#include <media/dvb_demux.h>
#include <media/dvbdev.h>
#include <media/dmxdev.h>

#include "ub320i_dvb_frontend.h"
#include "ub320i_dvb_feed_owner.h"
#include "ub320i_ts_oracle.h"
#include "ub320i_ts_pat.h"
#include "ub320i_stream_runtime.h"
#include "ub320i_keyring.h"

typedef int (*ub320i_dvb_feed_operation_fn)(
        void *context, struct dvb_demux_feed *feed);

struct ub320i_dvb_core {
        struct dvb_adapter adapter;
        struct dvb_demux demux;
        struct dmxdev dmxdev;
        struct ub320i_dvb_frontend frontend;
        struct ub320i_stream_runtime stream;
        struct ub320i_stream_device stream_device;
        struct mutex control_lock;
        ub320i_dvb_feed_operation_fn feed_start;
        ub320i_dvb_feed_operation_fn feed_stop;
        void *feed_context;
        struct ub320i_dvb_feed_owner feed_owner;
        /* Diagnostics: feed counters are guarded by control_lock. */
        u64 feed_starts;
        u64 feed_stops;
        u64 feed_start_errors;
        u64 feed_stop_errors;
        int last_feed_error;
        /* Updated by the ordered stream worker only; read racily for stats. */
        struct ub320i_ts_pat_oracle pat_oracle;
        struct ub320i_ts_psi_oracle psi_oracle;
        struct ub320i_pat_synth pat_synth;
        bool managed_feed_owner;
        bool adapter_registered;
        bool demux_initialized;
        bool dmxdev_initialized;
        bool stream_initialized;
        bool stream_device_initialized;
        bool initialized;
};

static inline int
ub320i_dvb_core_start_feed(struct dvb_demux_feed *feed)
{
        struct ub320i_dvb_core *core;
        int ret;

        if (!feed || !feed->demux)
                return -EINVAL;

        core = feed->demux->priv;
        if (!core || (!core->managed_feed_owner && !core->feed_start))
                return -EOPNOTSUPP;

        mutex_lock(&core->control_lock);
        if (core->managed_feed_owner)
                ret = ub320i_dvb_feed_owner_start(&core->feed_owner, feed,
                                                       feed->pid);
        else
                ret = core->feed_start(core->feed_context, feed);
        core->feed_starts++;
        if (ret) {
                core->feed_start_errors++;
                core->last_feed_error = ret;
        }
        mutex_unlock(&core->control_lock);
        dev_info(core->adapter.device, "DVB feed start pid=0x%04x result=%d\n",
                 feed->pid, ret);
        return ret;
}

static inline int
ub320i_dvb_core_stop_feed(struct dvb_demux_feed *feed)
{
        struct ub320i_dvb_core *core;
        int ret;

        if (!feed || !feed->demux)
                return -EINVAL;

        core = feed->demux->priv;
        if (!core || (!core->managed_feed_owner && !core->feed_stop))
                return -EOPNOTSUPP;

        mutex_lock(&core->control_lock);
        if (core->managed_feed_owner)
                ret = ub320i_dvb_feed_owner_stop(&core->feed_owner, feed);
        else
                ret = core->feed_stop(core->feed_context, feed);
        core->feed_stops++;
        if (ret) {
                core->feed_stop_errors++;
                core->last_feed_error = ret;
        }
        mutex_unlock(&core->control_lock);
        dev_info(core->adapter.device, "DVB feed stop pid=0x%04x result=%d\n",
                 feed->pid, ret);
        return ret;
}

/* Called by the ordered stream worker, once per validated 188-byte TS packet. */
static inline void
ub320i_dvb_core_consume_ts(void *context,
                           const ub320i_tssink_u8 packet[188])
{
        struct ub320i_dvb_core *core = context;

        if (!core || !core->demux_initialized)
                return;

        ub320i_ts_pat_oracle_observe(&core->pat_oracle, packet);
        ub320i_ts_psi_oracle_observe(&core->psi_oracle, packet);

        /* The chip sends no PAT; learn the program from the PMT and inject one. */
        ub320i_pat_synth_observe(&core->pat_synth, packet);
        if (ub320i_pat_synth_due(&core->pat_synth)) {
                u8 pat[UB320I_TS_ORACLE_PACKET_SIZE];

                ub320i_pat_synth_build(&core->pat_synth, pat);
                dvb_dmx_swfilter_packets(&core->demux, pat, 1);
        }
        dvb_dmx_swfilter_packets(&core->demux, packet, 1);
        ub320i_pat_synth_note_forwarded(&core->pat_synth);
}

/* Read-only diagnostic view of the stream path; see the stream_stats attribute. */
struct ub320i_dvb_core_stats {
        bool reader_started;
        int transform_mode;
        u64 feed_starts;
        u64 feed_stops;
        u64 feed_start_errors;
        u64 feed_stop_errors;
        int last_feed_error;
        struct ub320i_bulk_urb_snapshot bulk;
        u64 framer_records;
        u64 framer_duplicated_tails;
        u64 framer_discarded_bytes;
        u64 framer_resynchronizations;
        struct ub320i_ts_sink_stats sink;
        int sink_last_parse_error;
        struct ub320i_ts_monitor_stats monitor;
        struct ub320i_ts_pat_oracle pat;
        struct ub320i_ts_psi_oracle psi;
        u64 pat_injected;
        u64 pmt_seen;
};

static inline int
ub320i_dvb_core_stats_snapshot(struct ub320i_dvb_core *core,
                               struct ub320i_dvb_core_stats *out)
{
        if (!core || !out || !core->initialized || !core->stream_initialized)
                return -ENODEV;

        memset(out, 0, sizeof(*out));
        mutex_lock(&core->control_lock);
        out->feed_starts = core->feed_starts;
        out->feed_stops = core->feed_stops;
        out->feed_start_errors = core->feed_start_errors;
        out->feed_stop_errors = core->feed_stop_errors;
        out->last_feed_error = core->last_feed_error;
        mutex_unlock(&core->control_lock);

        out->reader_started = core->stream.reader_started;
        out->transform_mode = (int)core->stream.transform_mode;
        ub320i_bulk_urb_stats_snapshot(&core->stream.bulk, &out->bulk);
        out->framer_records = core->stream.crypto.framer.records_emitted;
        out->framer_duplicated_tails =
                core->stream.crypto.framer.duplicated_tail_blocks;
        out->framer_discarded_bytes = core->stream.crypto.framer.discarded_bytes;
        out->framer_resynchronizations =
                core->stream.crypto.framer.resynchronizations;
        out->sink = core->stream.sink.stats;
        out->sink_last_parse_error = core->stream.sink.last_parse_error;
        out->monitor = core->stream.sink.monitor.stats;
        out->pat = core->pat_oracle;
        out->psi = core->psi_oracle;
        out->pat_injected = core->pat_synth.injected;
        out->pmt_seen = core->pat_synth.pmt_seen;
        return 0;
}

static inline int
ub320i_dvb_core_retry_feed_stop(struct ub320i_dvb_core *core)
{
        int ret;
        if (!core || !core->managed_feed_owner)
                return -EINVAL;
        mutex_lock(&core->control_lock);
        ret = ub320i_dvb_feed_owner_retry_stop(&core->feed_owner);
        mutex_unlock(&core->control_lock);
        return ret;
}
static inline int
ub320i_dvb_core_cleanup(struct ub320i_dvb_core *core)
{
        int ret;
        /* Stop frontend polling/tuning before feed teardown can stop the RF path. */
        if (core->frontend.registered)
                ub320i_dvb_frontend_unregister(&core->frontend);

        if (core->dmxdev_initialized) {
                dvb_dmxdev_release(&core->dmxdev);
                core->dmxdev_initialized = false;
        } else if (core->demux_initialized && core->demux.users > 0) {
                /*
                 * Linux 6.8 dvb_dmxdev_init() opens the demux before
                 * allocating/registering its devices. Its later failure
                 * paths do not close that initial open.
                 */
                core->demux.dmx.close(&core->demux.dmx);
        }

        /* Retry a failed final stop before destroying its stream runtime. */
        if (core->managed_feed_owner) {
                ret = ub320i_dvb_core_retry_feed_stop(core);
                if (ret)
                        return ret;
        }
        if (core->stream_device_initialized) {
                ret = ub320i_stream_device_destroy(&core->stream_device);
                if (ret)
                        return ret;
                core->stream_device_initialized = false;
        }
        if (core->stream_initialized) {
                ub320i_stream_runtime_destroy(&core->stream);
                core->stream_initialized = false;
        }

        if (core->demux_initialized) {
                dvb_dmx_release(&core->demux);
                core->demux_initialized = false;
        }

        if (core->adapter_registered) {
                dvb_unregister_adapter(&core->adapter);
                core->adapter_registered = false;
        }
        return 0;
}

/*
 * Register DVB adapter/demux/frontend after the stream runtime has been
 * prepared. This helper does not start the device-side stream.
 */
static inline int
ub320i_dvb_core_register_nodes(struct ub320i_dvb_core *core,
                               struct device *parent,
                               const struct ub320i_transport_io *transport)
{
        /*
         * dvb_register_adapter() reads adapter_nums[] unconditionally (it is
         * indexed before any NULL check in 6.8), so NULL oopses. All entries
         * DVB_UNSET means "first free adapter number".
         */
        static short adapter_nums[DVB_MAX_ADAPTERS] = {
                [0 ... (DVB_MAX_ADAPTERS - 1)] = DVB_UNSET
        };
        int ret;

        ret = dvb_register_adapter(&core->adapter, "KWorld UB320-i",
                                   THIS_MODULE, parent, adapter_nums);
        if (ret < 0)
                goto err;
        core->adapter_registered = true;
        core->adapter.priv = core;

        core->demux.dmx.capabilities =
                DMX_TS_FILTERING | DMX_SECTION_FILTERING |
                DMX_MEMORY_BASED_FILTERING;
        core->demux.priv = core;
        core->demux.filternum = 32;
        core->demux.feednum = 32;
        core->demux.start_feed = ub320i_dvb_core_start_feed;
        core->demux.stop_feed = ub320i_dvb_core_stop_feed;

        ret = dvb_dmx_init(&core->demux);
        if (ret < 0)
                goto err;
        core->demux_initialized = true;

        ret = ub320i_dvb_frontend_register(&core->frontend,
                                           &core->adapter, transport,
                                           &core->control_lock);
        if (ret)
                goto err;

        core->dmxdev.filternum = core->demux.filternum;
        core->dmxdev.demux = &core->demux.dmx;
        core->dmxdev.capabilities = 0;
        ret = dvb_dmxdev_init(&core->dmxdev, &core->adapter);
        if (ret < 0)
                goto err;
        core->dmxdev_initialized = true;

        core->initialized = true;
        return 0;

err:
        ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return ret;
}

/*
 * Deterministic/controlled registration form. The caller supplies the AP/PC
 * key inputs and already-read 58-byte device configuration. Feed operations
 * are mandatory and remain device-specific; this function does not start
 * the device-side stream.
 */
static inline int
ub320i_dvb_core_register(struct ub320i_dvb_core *core,
                         struct usb_interface *intf,
                         struct device *parent,
                         const ub320i_crypto_u8 ap_key[
                                 UB320I_CRYPTO_AES128_KEY_SIZE],
                         const ub320i_crypto_u8 pc_session_key[
                                 UB320I_CRYPTO_AES128_KEY_SIZE],
                         const ub320i_crypto_u8 device_config[
                                 UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                         const struct ub320i_transport_io *transport,
                         ub320i_dvb_feed_operation_fn feed_start,
                         ub320i_dvb_feed_operation_fn feed_stop,
                         void *feed_context)
{
        int ret;

        if (!core || !intf || !parent || !ap_key || !pc_session_key ||
            !device_config || !transport || !transport->control_in ||
            !transport->delay_ms || !feed_start || !feed_stop)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);
        core->feed_start = feed_start;
        core->feed_stop = feed_stop;
        core->feed_context = feed_context;

        ret = ub320i_stream_runtime_init(
                        &core->stream, intf, ap_key, pc_session_key,
                        device_config, ub320i_dvb_core_consume_ts, core);
        if (ret)
                goto err;
        core->stream_initialized = true;

        return ub320i_dvb_core_register_nodes(core, parent, transport);

err:
        ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return ret;
}

/*
 * Linux-native session registration. The caller supplies only the AP key
 * selected from the confirmed effective HPVR profile and the validated
 * read-only device configuration. A fresh PC/session input is generated
 * inside the crypto helper and wiped after derivation; it is not supplied by
 * userspace and is never exposed through a module parameter. This API still
 * does not issue request 0x13, start the channel, or submit bulk URBs.
 *
 * The caller must keep feed_context, transport->context and the AP-key/config
 * buffers valid for the duration of this synchronous registration call.
 */
static inline int
ub320i_dvb_core_register_random(
                          struct ub320i_dvb_core *core,
                          struct usb_interface *intf,
                          struct device *parent,
                          const ub320i_crypto_u8 ap_key[
                                  UB320I_CRYPTO_AES128_KEY_SIZE],
                          const ub320i_crypto_u8 device_config[
                                  UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                          const struct ub320i_transport_io *transport,
                          ub320i_dvb_feed_operation_fn feed_start,
                          ub320i_dvb_feed_operation_fn feed_stop,
                          void *feed_context)
{
        int ret;

        if (!core || !intf || !parent || !ap_key || !device_config ||
            !transport || !transport->control_in || !transport->delay_ms ||
            !feed_start || !feed_stop)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);
        core->feed_start = feed_start;
        core->feed_stop = feed_stop;
        core->feed_context = feed_context;

        ret = ub320i_stream_runtime_init_random(
                        &core->stream, intf, ap_key, device_config,
                        ub320i_dvb_core_consume_ts, core);
        if (ret) {
                ub320i_dvb_core_cleanup(core);
                mutex_destroy(&core->control_lock);
                memzero_explicit(core, sizeof(*core));
                return ret;
        }
        core->stream_initialized = true;

        return ub320i_dvb_core_register_nodes(core, parent, transport);
}


/*
 * Register DVB nodes with the shared feed owner and a fresh kernel-generated
 * crypto session. Registration does not invoke start_stream or send USB
 * state-changing requests. The caller provides the confirmed AP key, validated
 * read-only device configuration, and device stream callbacks.
 */
/*
 * Device stream callbacks for the operational managed owner. These callbacks
 * are reached only on the first/last DVB feed transition, never at registration.
 */
static inline int ub320i_dvb_core_start_stream_device(void *context)
{
        return ub320i_stream_device_start(context);
}

static inline int ub320i_dvb_core_stop_stream_device(void *context)
{
        return ub320i_stream_device_stop(context);
}

static const struct ub320i_dvb_feed_owner_ops
ub320i_dvb_core_stream_device_ops = {
        .start_stream = ub320i_dvb_core_start_stream_device,
        .stop_stream = ub320i_dvb_core_stop_stream_device,
};

/*
 * Operational managed registration. This wires DVB first/last-feed ownership
 * to the concrete stream-device lifecycle (request 0x13, channel-zero filter
 * preparation, host reader, request 0x06, filter-run enable, and stop).
 *
 * Caller preconditions are intentionally strict: GPIO/secondary startup,
 * tuner/demodulator initialization, and any required PID-table programming
 * must already have completed successfully. Frontend tuning/status callbacks
 * also perform USB I/O after registration. This helper is not called from
 * probe and registration itself performs no state-changing USB operations.
 */
static inline int
ub320i_dvb_core_register_operational_from_session(
                         struct ub320i_dvb_core *core,
                         struct usb_interface *intf,
                         struct device *parent,
                         struct ub320i_crypto_session *session,
                         const struct ub320i_transport_io *transport,
                         bool issue_opaque_12)
{
        int ret;

        if (!core || !intf || !parent || !session || !session->initialized ||
            !transport || !transport->control_in || !transport->delay_ms)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);

        ret = ub320i_stream_runtime_init_from_session(
                        &core->stream, intf, session,
                        ub320i_dvb_core_consume_ts, core);
        if (ret)
                goto err;
        core->stream_initialized = true;

        ret = ub320i_stream_device_init(&core->stream_device, &core->stream,
                                        transport, issue_opaque_12);
        if (ret)
                goto err;
        core->stream_device_initialized = true;

        ret = ub320i_dvb_feed_owner_init(
                        &core->feed_owner, &ub320i_dvb_core_stream_device_ops,
                        &core->stream_device);
        if (ret)
                goto err;
        core->managed_feed_owner = true;

        return ub320i_dvb_core_register_nodes(core, parent, transport);
err:
        (void)ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return ret;
}

/*
 * Register managed DVB nodes from an already prepared software session.
 * Session ownership transfers to the stream runtime and the caller's session
 * is wiped. Registration creates software nodes only; feed callbacks are not
 * invoked and no USB state-changing request or URB submission occurs here.
 */
static inline int
ub320i_dvb_core_register_managed_from_session(
                         struct ub320i_dvb_core *core,
                         struct usb_interface *intf,
                         struct device *parent,
                         struct ub320i_crypto_session *session,
                         const struct ub320i_transport_io *transport,
                         const struct ub320i_dvb_feed_owner_ops *feed_ops,
                         void *feed_context)
{
        int ret;

        if (!core || !intf || !parent || !session || !session->initialized ||
            !transport || !transport->control_in || !transport->delay_ms ||
            !feed_ops || !feed_ops->start_stream || !feed_ops->stop_stream)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);
        ret = ub320i_dvb_feed_owner_init(&core->feed_owner, feed_ops,
                                         feed_context);
        if (ret)
                goto err;
        core->managed_feed_owner = true;
        ret = ub320i_stream_runtime_init_from_session(
                        &core->stream, intf, session,
                        ub320i_dvb_core_consume_ts, core);
        if (ret)
                goto err;
        core->stream_initialized = true;
        return ub320i_dvb_core_register_nodes(core, parent, transport);
err:
        (void)ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return ret;
}

/*
 * Register managed DVB nodes with a fresh kernel-generated session. The
 * caller provides the confirmed AP key, validated read-only device
 * configuration, and device stream callbacks.
 */
static inline int
ub320i_dvb_core_register_managed_random(
                         struct ub320i_dvb_core *core,
                         struct usb_interface *intf,
                         struct device *parent,
                         const ub320i_crypto_u8 ap_key[
                                 UB320I_CRYPTO_AES128_KEY_SIZE],
                         const ub320i_crypto_u8 device_config[
                                 UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                         const struct ub320i_transport_io *transport,
                         const struct ub320i_dvb_feed_owner_ops *feed_ops,
                         void *feed_context)
{
        struct ub320i_crypto_session session = { 0 };
        int ret;

        if (!ap_key || !device_config)
                return -EINVAL;

        ret = ub320i_crypto_session_derive_random_from_config(
                        &session, ap_key, device_config);
        if (!ret)
                ret = ub320i_dvb_core_register_managed_from_session(
                        core, intf, parent, &session, transport, feed_ops,
                        feed_context);

        ub320i_crypto_session_destroy(&session);
        return ret;
}

/*
 * Register the managed DVB path using a previously provisioned logon-key
 * reference. The reference must remain held by the caller for this call.
 * AP-key bytes are copied only for synchronous session derivation and wiped
 * on every return path; the runtime retains only derived session state.
 * This registers software nodes only and does not start USB operations or
 * invoke the injected stream callbacks.
 */
static inline int
ub320i_dvb_core_register_managed_random_from_key(
                         struct ub320i_dvb_core *core,
                         struct usb_interface *intf,
                         struct device *parent,
                         struct key *ap_key_ref,
                         const ub320i_crypto_u8 device_config[
                                 UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                         const struct ub320i_transport_io *transport,
                         const struct ub320i_dvb_feed_owner_ops *feed_ops,
                         void *feed_context)
{
        ub320i_crypto_u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE] = { 0 };
        int ret;

        if (!ap_key_ref || !device_config)
                return -EINVAL;

        ret = ub320i_keyring_copy_ap_key(ap_key_ref, ap_key);
        if (!ret)
                ret = ub320i_dvb_core_register_managed_random(
                        core, intf, parent, ap_key, device_config, transport,
                        feed_ops, feed_context);

        memzero_explicit(ap_key, sizeof(ap_key));
        return ret;
}

/*
 * Release DVB nodes before the stream runtime and demux storage. dmxdev
 * teardown closes active feeds, allowing the injected stop_feed operation to
 * stop the device before the host-side URBs/workqueue are destroyed.
 */
static inline int
ub320i_dvb_core_unregister(struct ub320i_dvb_core *core)
{
        int ret;
        if (!core || !core->initialized)
                return -EINVAL;
        ret = ub320i_dvb_core_cleanup(core);
        if (ret)
                return ret;
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return 0;
}


/*
 * USB-disconnect teardown. Quiesce the host reader and mark the device-side
 * channel gone before DVB-core releases feeds; their stop callbacks then
 * become no-ops instead of issuing control transfers to a vanished device.
 */
static inline int
ub320i_dvb_core_unregister_disconnected(struct ub320i_dvb_core *core)
{
        int ret;

        if (!core || !core->initialized)
                return -EINVAL;
        /* Drain frontend operations before the USB transport disappears. */
        ub320i_dvb_frontend_mark_disconnected(&core->frontend);
        if (core->stream_device_initialized) {
                ret = ub320i_stream_device_disconnect(&core->stream_device);
                if (ret)
                        return ret;
        }
        return ub320i_dvb_core_unregister(core);
}

#endif /* __KERNEL__ */

#endif /* UB320I_DVB_CORE_H */
