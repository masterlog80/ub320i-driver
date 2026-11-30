/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_DVB_CORE_H
#define UB320I_DVB_CORE_H

/*
 * Public DVB-core adapter/demux composition.
 *
 * Feed start/stop operations may be injected by the caller, or the optional
 * all-PID software-feed manager may start the shared stream on the first feed
 * and stop it after the last. The latter must only be used after full-TS
 * output is confirmed. A shared control mutex serializes each complete feed
 * operation with frontend tuning/status transactions; callbacks run with
 * this mutex held and must not acquire it recursively.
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
#include "ub320i_feed_manager.h"
#include "ub320i_stream_runtime.h"

typedef int (*ub320i_dvb_feed_operation_fn)(
        void *context, struct dvb_demux_feed *feed);

/*
 * Optional all-PID software-demux feed manager. It starts the device stream
 * for the first DVB feed and stops it after the last feed closes. It does not
 * program hardware PID slots; use only after all-PID transport output has
 * been confirmed on this board.
 *
 * The DVB core's shared control_lock serializes access; this helper has no
 * separate lock.
 */
struct ub320i_dvb_software_feed_manager {
        struct ub320i_stream_device *stream_device;
        struct ub320i_feed_manager feeds;
};

static inline int
ub320i_dvb_software_stream_start(void *context)
{
        return ub320i_stream_device_start(context);
}

static inline int
ub320i_dvb_software_stream_stop(void *context)
{
        return ub320i_stream_device_stop(context);
}

static const struct ub320i_feed_manager_ops
ub320i_dvb_software_feed_ops = {
        .start = ub320i_dvb_software_stream_start,
        .stop = ub320i_dvb_software_stream_stop,
};

static inline int
ub320i_dvb_software_feed_manager_init(
                struct ub320i_dvb_software_feed_manager *manager,
                struct ub320i_stream_device *stream_device)
{
        int ret;

        if (!manager || !stream_device || !stream_device->runtime ||
            !stream_device->transport)
                return -EINVAL;

        memset(manager, 0, sizeof(*manager));
        manager->stream_device = stream_device;
        ret = ub320i_feed_manager_init(&manager->feeds,
                                       &ub320i_dvb_software_feed_ops,
                                       stream_device);
        if (ret)
                memset(manager, 0, sizeof(*manager));
        return ret;
}

static inline int
ub320i_dvb_software_feed_start(void *context, struct dvb_demux_feed *feed)
{
        struct ub320i_dvb_software_feed_manager *manager = context;

        if (!manager || !manager->stream_device || !feed)
                return -EINVAL;

        return ub320i_feed_manager_start(&manager->feeds, feed);
}

static inline int
ub320i_dvb_software_feed_stop(void *context, struct dvb_demux_feed *feed)
{
        struct ub320i_dvb_software_feed_manager *manager = context;

        if (!manager || !manager->stream_device || !feed)
                return -EINVAL;

        return ub320i_feed_manager_stop(&manager->feeds, feed);
}

struct ub320i_dvb_core {
        struct dvb_adapter adapter;
        struct dvb_demux demux;
        struct dmxdev dmxdev;
        struct ub320i_dvb_frontend frontend;
        struct ub320i_stream_runtime stream;
        struct ub320i_stream_device stream_device;
        struct ub320i_dvb_software_feed_manager software_feeds;
        struct mutex control_lock;
        ub320i_dvb_feed_operation_fn feed_start;
        ub320i_dvb_feed_operation_fn feed_stop;
        void *feed_context;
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
        if (!core || !core->feed_start)
                return -EOPNOTSUPP;

        mutex_lock(&core->control_lock);
        ret = core->feed_start(core->feed_context, feed);
        mutex_unlock(&core->control_lock);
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
        if (!core || !core->feed_stop)
                return -EOPNOTSUPP;

        mutex_lock(&core->control_lock);
        ret = core->feed_stop(core->feed_context, feed);
        mutex_unlock(&core->control_lock);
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

        dvb_dmx_swfilter_packets(&core->demux, packet, 1);
}

static inline void
ub320i_dvb_core_cleanup(struct ub320i_dvb_core *core)
{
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

        if (core->stream_device_initialized &&
            (core->stream_device.lifecycle.reader_started ||
             core->stream_device.lifecycle.channel_started))
                (void)ub320i_stream_device_stop(&core->stream_device);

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
        int ret;

        ret = dvb_register_adapter(&core->adapter, "KWorld UB320-i",
                                   THIS_MODULE, parent, NULL);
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
 * Linux-native registration form. It performs the captured read-only 0x0C
 * configuration read and prepares a CSPRNG-backed session using the recovered
 * default AP key. It still does not send 0x13, initialize GPIO, start channel
 * zero, submit URBs, or activate a DVB feed. Feed callbacks are mandatory and
 * must be supplied by the eventual device-specific feed implementation.
 */
static inline int
ub320i_dvb_core_register_default(struct ub320i_dvb_core *core,
                                 struct usb_interface *intf,
                                 struct device *parent,
                                 const struct ub320i_transport_io *transport,
                                 ub320i_dvb_feed_operation_fn feed_start,
                                 ub320i_dvb_feed_operation_fn feed_stop,
                                 void *feed_context)
{
        int ret;

        if (!core || !intf || !parent || !transport ||
            !transport->control_in || !transport->delay_ms ||
            !feed_start || !feed_stop)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);
        core->feed_start = feed_start;
        core->feed_stop = feed_stop;
        core->feed_context = feed_context;

        ret = ub320i_stream_runtime_init_default_from_device(
                        &core->stream, intf, transport,
                        ub320i_dvb_core_consume_ts, core);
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
 * Register the optional all-PID software-demux path. The caller must pass
 * all_pid_output_confirmed=true only after validating that the UB320-i emits
 * a complete TS without hardware PID-table writes. The supplied Windows
 * capture bypasses its PID-table writer but does not, by itself, prove this.
 *
 * The caller must also complete GPIO/secondary startup and tuner
 * initialization before exposing the frontend. This function performs only
 * the read-only 0x0C config read and host-side setup; the first feed performs
 * the captured state-changing stream sequence.
 */
static inline int
ub320i_dvb_core_register_default_software(
                                 struct ub320i_dvb_core *core,
                                 struct usb_interface *intf,
                                 struct device *parent,
                                 const struct ub320i_transport_io *transport,
                                 bool all_pid_output_confirmed)
{
        int ret;

        if (!all_pid_output_confirmed)
                return -EOPNOTSUPP;
        if (!core || !intf || !parent || !transport ||
            !transport->control_in || !transport->delay_ms)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);
        core->feed_start = ub320i_dvb_software_feed_start;
        core->feed_stop = ub320i_dvb_software_feed_stop;
        core->feed_context = &core->software_feeds;

        ret = ub320i_stream_runtime_init_default_from_device(
                        &core->stream, intf, transport,
                        ub320i_dvb_core_consume_ts, core);
        if (ret)
                goto err;
        core->stream_initialized = true;

        ret = ub320i_stream_device_init(&core->stream_device,
                                        &core->stream, transport);
        if (ret)
                goto err;
        core->stream_device_initialized = true;

        ret = ub320i_dvb_software_feed_manager_init(
                        &core->software_feeds, &core->stream_device);
        if (ret)
                goto err;

        return ub320i_dvb_core_register_nodes(core, parent, transport);

err:
        ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return ret;
}

/*
 * Mode-aware all-PID software-demux registration. The caller must confirm
 * full-TS output and provide the actual device type and separate stream-mode
 * byte; the latter is not yet derived by the Linux driver. The runtime performs
 * only the read-only capability/EEPROM probes and host-side allocation here.
 * No stream is started until the first DVB feed.
 */
static inline int
ub320i_dvb_core_register_default_software_mode(
                                 struct ub320i_dvb_core *core,
                                 struct usb_interface *intf,
                                 struct device *parent,
                                 const struct ub320i_transport_io *transport,
                                 ub320i_transport_u8 device_type,
                                 ub320i_transport_u8 alternate_stream_mode,
                                 bool all_pid_output_confirmed)
{
        int ret;

        if (!all_pid_output_confirmed)
                return -EOPNOTSUPP;
        if (!core || !intf || !parent || !transport ||
            !transport->control_in || !transport->delay_ms)
                return -EINVAL;

        memset(core, 0, sizeof(*core));
        mutex_init(&core->control_lock);
        core->feed_start = ub320i_dvb_software_feed_start;
        core->feed_stop = ub320i_dvb_software_feed_stop;
        core->feed_context = &core->software_feeds;

        ret = ub320i_stream_runtime_init_default_from_device_mode(
                        &core->stream, intf, transport, device_type,
                        alternate_stream_mode,
                        ub320i_dvb_core_consume_ts, core);
        if (ret)
                goto err;
        core->stream_initialized = true;

        ret = ub320i_stream_device_init(&core->stream_device,
                                        &core->stream, transport);
        if (ret)
                goto err;
        core->stream_device_initialized = true;

        ret = ub320i_dvb_software_feed_manager_init(
                        &core->software_feeds, &core->stream_device);
        if (ret)
                goto err;

        return ub320i_dvb_core_register_nodes(core, parent, transport);

err:
        ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
        return ret;
}

/*
 * Release DVB nodes before the stream runtime and demux storage. dmxdev
 * teardown closes active feeds, allowing the injected stop_feed operation to
 * stop the device before the host-side URBs/workqueue are destroyed.
 */
static inline void
ub320i_dvb_core_unregister(struct ub320i_dvb_core *core)
{
        if (!core || !core->initialized)
                return;

        ub320i_dvb_core_cleanup(core);
        mutex_destroy(&core->control_lock);
        memzero_explicit(core, sizeof(*core));
}

#endif /* __KERNEL__ */

#endif /* UB320I_DVB_CORE_H */
