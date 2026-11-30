/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_RUNTIME_H
#define UB320I_STREAM_RUNTIME_H

/*
 * End-to-end dormant host-side stream chain:
 *
 * bulk-IN URBs -> submission-ordered process-context drain -> type-0x11
 * framer/AES transform -> 188-byte TS validator/monitor -> caller consumer.
 *
 * This composes existing helpers only. It does not send request 0x06/0x07,
 * program PID filters, initialize GPIO, or start/stop the device-side stream.
 * The caller owns the consumer context and must keep it alive until destroy.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/usb.h>
#include <linux/types.h>
#include <linux/string.h>

#include "ub320i_bulk_urb.h"
#include "ub320i_crypto_pipeline.h"
#include "ub320i_crypto_session.h"
#include "ub320i_crypto_session_transport.h"
#include "ub320i_ts_sink.h"

struct ub320i_stream_runtime {
        struct ub320i_crypto_session session;
        struct ub320i_crypto_pipeline crypto;
        struct ub320i_ts_sink sink;
        struct ub320i_bulk_urb bulk;
        size_t discarded_tail_bytes;
        bool initialized;
        bool reader_started;
};

/*
 * Initialize the host-side sink, decrypt pipeline and dormant bulk-URB
 * adapter after the caller has derived the session. No USB control request
 * or endpoint submission is performed here.
 */
static inline int
ub320i_stream_runtime_finish_init(struct ub320i_stream_runtime *runtime,
                                 struct usb_interface *intf,
                                 ub320i_ts_sink_record_fn consume,
                                 void *consume_context)
{
        int ret;

        if (!runtime || !intf || !consume ||
            !runtime->session.initialized)
                return -EINVAL;

        ret = ub320i_ts_sink_init(&runtime->sink, consume, consume_context);
        if (ret)
                goto err_session;

        ret = ub320i_crypto_pipeline_init(&runtime->crypto,
                                          &runtime->session,
                                          ub320i_ts_sink_record,
                                          &runtime->sink);
        if (ret)
                goto err_sink;

        ret = ub320i_bulk_urb_init(&runtime->bulk, intf, 0x81,
                                   ub320i_crypto_pipeline_urb_data,
                                   &runtime->crypto);
        if (ret)
                goto err_crypto;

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
 * Deterministic initializer used by the CPU-only KAT and controlled tests.
 * It accepts explicit AP/PC keys and the captured 58-byte device config.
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

        if (!runtime || !intf || !consume)
                return -EINVAL;

        memset(runtime, 0, sizeof(*runtime));
        ret = ub320i_crypto_session_derive_from_config(
                        &runtime->session, ap_key, pc_session_key,
                        device_config);
        if (ret) {
                memzero_explicit(runtime, sizeof(*runtime));
                return ret;
        }

        return ub320i_stream_runtime_finish_init(runtime, intf, consume,
                                                 consume_context);
}

/*
 * Experimental Linux runtime initializer. It uses the normal/default AP key
 * and a fresh random PC/session input, then prepares the dormant host-side
 * pipeline. It sends no control requests and does not start endpoint 0x81.
 * The random-PC-key strategy still requires live hardware validation.
 */
static inline int
ub320i_stream_runtime_init_random_pc_key(
                           struct ub320i_stream_runtime *runtime,
                           struct usb_interface *intf,
                           const ub320i_crypto_u8 device_config[
                                   UB320I_CRYPTO_DEVICE_CONFIG_SIZE],
                           ub320i_ts_sink_record_fn consume,
                           void *consume_context)
{
        int ret;

        if (!runtime || !intf || !consume)
                return -EINVAL;

        memset(runtime, 0, sizeof(*runtime));
        ret = ub320i_crypto_session_derive_random_from_config(
                        &runtime->session, device_config);
        if (ret) {
                memzero_explicit(runtime, sizeof(*runtime));
                return ret;
        }

        return ub320i_stream_runtime_finish_init(runtime, intf, consume,
                                                 consume_context);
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
        if (!runtime || !runtime->initialized ||
            !runtime->session.initialized)
                return -EINVAL;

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

#endif /* __KERNEL__ */

#endif /* UB320I_STREAM_RUNTIME_H */
