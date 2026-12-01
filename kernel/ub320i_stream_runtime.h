/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_RUNTIME_H
#define UB320I_STREAM_RUNTIME_H

/*
 * End-to-end dormant host-side stream chain:
 *
 * bulk-IN URBs -> submission-ordered process-context drain -> type-0x11
 * framer/mode-selected copy-or-AES transform -> 188-byte TS validator/monitor
 * -> caller consumer.
 *
 * The optional lifecycle adapter at the end composes the captured type-0x11
 * activation order through injected transport callbacks. Neither runtime nor
 * lifecycle is called from probe. PID-table programming, GPIO startup and
 * tuner/demodulator initialization remain caller preconditions. The caller
 * owns the consumer context and must keep it alive until destroy.
 */
#ifdef __KERNEL__
#include <linux/compiler.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/usb.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include "ub320i_bulk_urb.h"
#include "ub320i_bridge.h"
#include "ub320i_crypto_pipeline.h"
#include "ub320i_stream_lifecycle.h"
#include "ub320i_crypto_session.h"
#include "ub320i_crypto_session_transport.h"
#include "ub320i_ts_sink.h"
#include "ub320i_stream_mode.h"

struct ub320i_stream_runtime {
        struct ub320i_crypto_session session;
        struct ub320i_crypto_pipeline crypto;
        struct ub320i_ts_sink sink;
        struct ub320i_bulk_urb bulk;
        enum ub320i_stream_transform_mode transform_mode;
        size_t discarded_tail_bytes;
        bool initialized;
        bool reader_started;
};

/*
 * Bind the selected packet mode and optional AES session to the software
 * stream components.
 * This allocates host resources only; it sends no device control request and
 * submits no URB.
 */
static inline int
ub320i_stream_runtime_bind(struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           enum ub320i_stream_transform_mode transform_mode,
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        int ret;

        if (!runtime || !intf || !consume)
                return -EINVAL;

        ret = ub320i_ts_sink_init(&runtime->sink, consume, consume_context);
        if (ret)
                goto err_session;

        ret = ub320i_crypto_pipeline_init(&runtime->crypto,
                                          transform_mode,
                                          transform_mode == UB320I_STREAM_TRANSFORM_TYPE11_AES ?
                                                  &runtime->session : NULL,
                                          ub320i_ts_sink_record,
                                          &runtime->sink);
        if (ret)
                goto err_sink;

        ret = ub320i_bulk_urb_init(&runtime->bulk, intf, 0x81,
                                   ub320i_crypto_pipeline_urb_data,
                                   &runtime->crypto);
        if (ret)
                goto err_crypto;

        runtime->transform_mode = transform_mode;
        runtime->initialized = true;
        return 0;

err_crypto:
        ub320i_crypto_pipeline_destroy(&runtime->crypto);
err_sink:
        ub320i_ts_sink_destroy(&runtime->sink);
err_session:
        ub320i_crypto_session_destroy(&runtime->session);
        memzero_explicit(runtime, sizeof(*runtime));
        return ret;
}

/*
 * Prepare the software chain with explicit AP and PC/session keys plus the
 * raw 58-byte device configuration response. No URB is allocated/submitted
 * and no device control request is sent here.
 */
static inline int
ub320i_stream_runtime_init(struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           const ub320i_crypto_u8 ap_key[
                                   UB320I_CRYPTO_AES128_KEY_SIZE],
                           const ub320i_crypto_u8 pc_session_key[
                                   UB320I_CRYPTO_AES128_KEY_SIZE],
                           const ub320i_crypto_u8 device_config[
                                   UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        int ret;

        if (!runtime || !intf || !ap_key || !pc_session_key ||
            !device_config || !consume)
                return -EINVAL;

        memset(runtime, 0, sizeof(*runtime));
        ret = ub320i_crypto_session_derive_from_config(
                        &runtime->session, ap_key, pc_session_key,
                        device_config);
        if (ret) {
                memzero_explicit(runtime, sizeof(*runtime));
                return ret;
        }

        return ub320i_stream_runtime_bind(
                        runtime, intf, UB320I_STREAM_TRANSFORM_TYPE11_AES,
                        consume, consume_context);
}

/*
 * Linux-native session initializer. A fresh random 16-byte PC/session input
 * is generated and wiped inside the crypto helper; only the derived AES
 * context and 0x13 parameter bytes remain in the runtime. This is plausible
 * from static code flow but has not been accepted/validated by the hardware.
 * It sends no USB requests and submits no URBs.
 */
static inline int
ub320i_stream_runtime_init_random(
                           struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           const ub320i_crypto_u8 ap_key[
                                   UB320I_CRYPTO_AES128_KEY_SIZE],
                           const ub320i_crypto_u8 device_config[
                                   UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        int ret;

        if (!runtime || !intf || !ap_key || !device_config || !consume)
                return -EINVAL;

        memset(runtime, 0, sizeof(*runtime));
        ret = ub320i_crypto_session_derive_random_from_config(
                        &runtime->session, ap_key, device_config);
        if (ret) {
                memzero_explicit(runtime, sizeof(*runtime));
                return ret;
        }

        return ub320i_stream_runtime_bind(
                        runtime, intf, UB320I_STREAM_TRANSFORM_TYPE11_AES,
                        consume, consume_context);
}

/*
 * Prepare a copy-mode runtime without deriving or retaining an AES session.
 * The caller must select this mode from a successful read-only capability
 * probe using ub320i_stream_mode_select(). No device control request is sent
 * and no URB is submitted here.
 */
static inline int
ub320i_stream_runtime_init_copy(
                           struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        if (!runtime || !intf || !consume)
                return -EINVAL;

        memset(runtime, 0, sizeof(*runtime));
        return ub320i_stream_runtime_bind(
                        runtime, intf, UB320I_STREAM_TRANSFORM_COPY,
                        consume, consume_context);
}

/*
 * Select the Windows type-0x11 packet branch using the captured read-only
 * capability probe. The separate stream-mode byte is explicit because its
 * nonzero branch is not reconstructed. AES mode reads the validated EEPROM
 * block and derives a fresh Linux session using the candidate normal/default
 * AP key below. The effective HPVR NsDEV.ini profile is unresolved, so the
 * resulting AES context is provisional: do not program 0x13 or start the
 * reader/channel until the effective profile is confirmed. Copy mode needs no
 * AES session. This performs only read-only control requests and host
 * allocation.
 */
static inline int
ub320i_stream_runtime_init_default_from_device_mode(
                           struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           const struct ub320i_transport_io *transport,
                           ub320i_transport_u8 device_type,
                           ub320i_transport_u8 alternate_stream_mode,
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        struct ub320i_startup_report report = { 0 };
        ub320i_crypto_u8 device_config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE] = { 0 };
        enum ub320i_stream_transform_mode mode;
        int ret;

        if (!runtime || !intf || !transport || !transport->control_in ||
            !transport->delay_ms || !consume)
                return -EINVAL;

        ret = ub320i_stream_mode_select(device_type, false,
                                        alternate_stream_mode, &mode);
        if (ret)
                return ret;

        ret = ub320i_transport_capability_probe(transport, &report);
        if (ret)
                return ret;

        ret = ub320i_stream_mode_select(device_type,
                                        report.capability_supported,
                                        alternate_stream_mode, &mode);
        if (ret)
                return ret;

        memset(runtime, 0, sizeof(*runtime));
        runtime->transform_mode = mode;
        if (mode == UB320I_STREAM_TRANSFORM_COPY)
                return ub320i_stream_runtime_bind(
                        runtime, intf, mode, consume, consume_context);

        ret = ub320i_transport_read_device_config(transport, device_config);
        if (!ret)
                ret = ub320i_crypto_session_derive_random_from_config(
                        &runtime->session, ub320i_crypto_default_ap_key,
                        device_config);
        memzero_explicit(device_config, sizeof(device_config));
        if (ret) {
                memzero_explicit(runtime, sizeof(*runtime));
                return ret;
        }

        return ub320i_stream_runtime_bind(
                        runtime, intf, mode, consume, consume_context);
}

/*
 * Candidate-only AES-path convenience initializer for the presumed
 * normal/default AP-key branch. The effective HPVR NsDEV.ini profile has not
 * been confirmed, so the resulting AES context is provisional: do not program
 * 0x13 or start the reader/channel until the effective profile is confirmed.
 * Unlike the mode-aware initializer above, it does not probe the capability
 * branch; use it only when AES mode is already established. It performs the
 * read-only 0x0C configuration request and derives a fresh random PC/session
 * input. It does not send 0x13, initialize GPIO, submit URBs, or start the
 * channel.
 */
static inline int
ub320i_stream_runtime_init_default_from_device(
                           struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           const struct ub320i_transport_io *transport,
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        ub320i_crypto_u8 device_config[UB320I_CRYPTO_DEVICE_CONFIG_SIZE];
        int ret;

        if (!runtime || !intf || !transport || !transport->control_in ||
            !consume)
                return -EINVAL;

        ret = ub320i_transport_read_device_config(transport, device_config);
        if (!ret)
                ret = ub320i_stream_runtime_init_random(
                        runtime, intf, ub320i_crypto_default_ap_key,
                        device_config, consume, consume_context);

        memzero_explicit(device_config, sizeof(device_config));
        return ret;
}

/*
 * Send the session-derived 0x13 parameter sequence using the captured
 * initial delay and retry policy. This is an explicit state-changing
 * operation and is intentionally not called by init, probe, or disconnect.
 */
static inline int
ub320i_stream_runtime_program_crypto_parameters(
                struct ub320i_stream_runtime *runtime,
                const struct ub320i_transport_io *transport)
{
        if (!runtime || !runtime->initialized)
                return -EINVAL;
        if (runtime->transform_mode == UB320I_STREAM_TRANSFORM_COPY)
                return 0;
        if (runtime->transform_mode != UB320I_STREAM_TRANSFORM_TYPE11_AES)
                return -EINVAL;
        if (!runtime->session.initialized)
                return -ENOKEY;

        return ub320i_crypto_session_initialize_parameters(
                        transport, &runtime->session);
}

/*
 * Submit host-side bulk-IN URBs. The device-side stream must already have
 * been prepared by the caller in the protocol-correct order. This function
 * does not send the device-side start request.
 */
static inline int
ub320i_stream_runtime_start_reader(struct ub320i_stream_runtime *runtime)
{
        int ret;

        if (!runtime || !runtime->initialized)
                return -EINVAL;
        if (runtime->reader_started)
                return -EBUSY;

        ret = ub320i_crypto_pipeline_reset(&runtime->crypto);
        if (ret)
                return ret;
        ub320i_ts_sink_reset(&runtime->sink);
        runtime->discarded_tail_bytes = 0;

        ret = ub320i_bulk_urb_start_reader(&runtime->bulk);
        if (!ret)
                runtime->reader_started = true;
        return ret;
}

/*
 * Stop host-side URBs, wait for the drain worker, and discard any incomplete
 * final vendor record. The caller remains responsible for device-side stop.
 */
static inline int
ub320i_stream_runtime_stop_reader(struct ub320i_stream_runtime *runtime)
{
        int ret;

        if (!runtime || !runtime->initialized)
                return -EINVAL;

        ret = ub320i_bulk_urb_stop_reader(&runtime->bulk);
        runtime->reader_started = false;
        runtime->discarded_tail_bytes =
                ub320i_crypto_pipeline_finish(&runtime->crypto);
        return ret;
}

/*
 * Destroy in dependency order: quiesce USB/workqueue callbacks first, then
 * clear the framer, TS sink and ephemeral AES session. No device control
 * request is issued.
 */
static inline void
ub320i_stream_runtime_destroy(struct ub320i_stream_runtime *runtime)
{
        size_t discarded;

        if (!runtime || !runtime->initialized)
                return;

        ub320i_bulk_urb_destroy(&runtime->bulk);
        runtime->reader_started = false;
        discarded = ub320i_crypto_pipeline_finish(&runtime->crypto);
        ub320i_crypto_pipeline_destroy(&runtime->crypto);
        ub320i_ts_sink_destroy(&runtime->sink);
        ub320i_crypto_session_destroy(&runtime->session);
        memzero_explicit(runtime, sizeof(*runtime));
        runtime->discarded_tail_bytes = discarded;
}


/*
 * Concrete adapter for the already reconstructed channel-zero stream
 * lifecycle. It binds the session, filter preparation, host URB reader and
 * channel commands without making any probe-time call.
 *
 * Preconditions not implemented here: successful GPIO/secondary startup,
 * tuner/demodulator initialization, and any required PID-table setup. The
 * 0x0A response is retained as an opaque byte only. Stop sends 0x07 before
 * quiescing the host reader; it deliberately does not guess whether the
 * filter-run bit or 0x13 state needs a separate shutdown write.
 */
struct ub320i_stream_device {
        struct ub320i_stream_lifecycle lifecycle;
        struct ub320i_stream_runtime *runtime;
        const struct ub320i_transport_io *transport;
        struct mutex lifecycle_lock;
        struct work_struct error_teardown_work;
        ub320i_transport_u8 opaque_filter_state;
        int reader_error;
        bool shutting_down;
        bool initialized;
};

/*
 * The bulk-reader error callback runs on the reader's ordered workqueue.
 * It only records the error and queues teardown on the system workqueue;
 * it must never stop the reader synchronously from its own workqueue.
 */
static inline void
ub320i_stream_device_reader_error(void *context, int status)
{
        struct ub320i_stream_device *device = context;

        WRITE_ONCE(device->reader_error, status);
        if (!READ_ONCE(device->shutting_down))
                schedule_work(&device->error_teardown_work);
}

/* Process-context owner cleanup, serialized against explicit start/stop. */
static inline void
ub320i_stream_device_error_teardown_worker(struct work_struct *work)
{
        struct ub320i_stream_device *device =
                container_of(work, struct ub320i_stream_device,
                             error_teardown_work);

        mutex_lock(&device->lifecycle_lock);
        if (!device->shutting_down)
                (void)ub320i_stream_lifecycle_stop(&device->lifecycle);
        mutex_unlock(&device->lifecycle_lock);
}

static inline int
ub320i_stream_device_initialize_parameters(void *context)
{
        struct ub320i_stream_device *device = context;

        return ub320i_stream_runtime_program_crypto_parameters(
                device->runtime, device->transport);
}

static inline int
ub320i_stream_device_prepare_filter(void *context)
{
        struct ub320i_stream_device *device = context;

        return ub320i_transport_prepare_channel0_filter(
                device->transport, &device->opaque_filter_state);
}

static inline int
ub320i_stream_device_start_reader(void *context)
{
        struct ub320i_stream_device *device = context;

        return ub320i_stream_runtime_start_reader(device->runtime);
}

static inline int
ub320i_stream_device_start_channel(void *context)
{
        struct ub320i_stream_device *device = context;

        return ub320i_transport_channel_command(
                device->transport, UB320I_BRIDGE_REQ_STREAM_START, 0);
}

static inline int
ub320i_stream_device_set_filter_run(void *context, bool enabled)
{
        struct ub320i_stream_device *device = context;
        ub320i_transport_u8 value = 0;
        int ret;

        ret = ub320i_transport_filter_set_run(device->transport, enabled,
                                              &value);
        if (ret)
                return ret;
        if (!!(value & UB320I_FILTER_CONTROL_RUN_BIT) != !!enabled)
                return -EREMOTEIO;
        return 0;
}

static inline int
ub320i_stream_device_stop_channel(void *context)
{
        struct ub320i_stream_device *device = context;

        return ub320i_transport_channel_command(
                device->transport, UB320I_BRIDGE_REQ_STREAM_STOP, 0);
}

static inline int
ub320i_stream_device_stop_reader(void *context)
{
        struct ub320i_stream_device *device = context;

        return ub320i_stream_runtime_stop_reader(device->runtime);
}

static const struct ub320i_stream_lifecycle_ops
ub320i_stream_device_lifecycle_ops = {
        .initialize_parameters = ub320i_stream_device_initialize_parameters,
        .prepare_filter = ub320i_stream_device_prepare_filter,
        .start_reader = ub320i_stream_device_start_reader,
        .start_channel = ub320i_stream_device_start_channel,
        .enable_filter_run = ub320i_stream_device_set_filter_run,
        .stop_channel = ub320i_stream_device_stop_channel,
        .stop_reader = ub320i_stream_device_stop_reader,
};

/* Bind a fully initialized runtime to transport; this sends no USB requests. */
static inline int
ub320i_stream_device_init(struct ub320i_stream_device *device,
                          struct ub320i_stream_runtime *runtime,
                          const struct ub320i_transport_io *transport)
{
        int ret;

        if (!device || !runtime || !runtime->initialized || !transport ||
            !transport->control_in || !transport->delay_ms)
                return -EINVAL;

        memset(device, 0, sizeof(*device));
        device->runtime = runtime;
        device->transport = transport;
        mutex_init(&device->lifecycle_lock);
        INIT_WORK(&device->error_teardown_work,
                  ub320i_stream_device_error_teardown_worker);
        ret = ub320i_stream_lifecycle_init(
                &device->lifecycle, &ub320i_stream_device_lifecycle_ops,
                device);
        if (ret)
                goto err_mutex;

        ret = ub320i_bulk_urb_set_error_handler(
                &runtime->bulk, ub320i_stream_device_reader_error, device);
        if (ret)
                goto err_mutex;

        device->initialized = true;
        return 0;

err_mutex:
        mutex_destroy(&device->lifecycle_lock);
        memzero_explicit(device, sizeof(*device));
        return ret;
}

/*
 * Start/stop are serialized with asynchronous reader-error teardown. Startup
 * remains an explicit caller operation; initialization never starts hardware.
 */
static inline int
ub320i_stream_device_start(struct ub320i_stream_device *device)
{
        int ret;

        if (!device || !device->initialized || !device->runtime ||
            !device->transport)
                return -EINVAL;

        /*
         * A notification from the previous run may already be queued on the
         * system workqueue. Drain it before a new session can start, otherwise
         * stale error cleanup could stop the newly started stream.
         */
        mutex_lock(&device->lifecycle_lock);
        if (device->shutting_down) {
                mutex_unlock(&device->lifecycle_lock);
                return -ESHUTDOWN;
        }
        if (device->lifecycle.state == UB320I_STREAM_LIFECYCLE_RUNNING ||
            device->lifecycle.reader_started ||
            device->lifecycle.channel_started) {
                mutex_unlock(&device->lifecycle_lock);
                return -EBUSY;
        }
        mutex_unlock(&device->lifecycle_lock);
        cancel_work_sync(&device->error_teardown_work);

        mutex_lock(&device->lifecycle_lock);
        if (device->shutting_down)
                ret = -ESHUTDOWN;
        else
                ret = ub320i_stream_lifecycle_start(&device->lifecycle);
        mutex_unlock(&device->lifecycle_lock);
        return ret;
}

static inline int
ub320i_stream_device_stop(struct ub320i_stream_device *device)
{
        int ret;

        if (!device || !device->initialized || !device->runtime ||
            !device->transport)
                return -EINVAL;

        mutex_lock(&device->lifecycle_lock);
        ret = ub320i_stream_lifecycle_stop(&device->lifecycle);
        mutex_unlock(&device->lifecycle_lock);
        return ret;
}

/*
 * Final owner teardown. Mark shutdown before stopping so a racing reader
 * notification cannot enqueue new owner work. Stop quiesces the reader;
 * cancel the already queued owner work only after dropping lifecycle_lock,
 * because that worker takes the same lock.
 */
static inline int
ub320i_stream_device_destroy(struct ub320i_stream_device *device)
{
        int ret;

        if (!device || !device->initialized)
                return -EINVAL;

        mutex_lock(&device->lifecycle_lock);
        device->shutting_down = true;
        ret = ub320i_stream_lifecycle_stop(&device->lifecycle);
        mutex_unlock(&device->lifecycle_lock);

        /* The reader is quiesced; detach its callback before owner memory dies. */
        (void)ub320i_bulk_urb_set_error_handler(&device->runtime->bulk,
                                                NULL, NULL);
        cancel_work_sync(&device->error_teardown_work);
        if (ret)
                return ret; /* Keep ownership state so destroy can be retried. */

        device->initialized = false;
        mutex_destroy(&device->lifecycle_lock);
        return 0;
}

#endif /* __KERNEL__ */

#endif /* UB320I_STREAM_RUNTIME_H */
