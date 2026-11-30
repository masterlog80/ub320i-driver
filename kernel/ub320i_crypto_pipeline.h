/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CRYPTO_PIPELINE_H
#define UB320I_CRYPTO_PIPELINE_H

/*
 * Offline-capable type-0x11 record pipeline:
 * bulk byte chunks -> 0xC7/188-byte framer -> 0x47 normalization ->
 * captured AES record transform -> caller-owned record consumer.
 *
 * The consumer is called synchronously in the caller's context. When used as
 * the dormant bulk-URB adapter callback, that is the adapter's ordered
 * workqueue/process context. The consumer must consume or copy the record
 * before returning and must not retain the supplied pointer.
 *
 * This header does not allocate URBs, send control requests, initialize the
 * device, or register a DVB demux. Passing its output to a TS demux is not
 * proof that the transformed records are valid MPEG-TS.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>

#include "ub320i_bulk_framer.h"
#include "ub320i_crypto_session.h"
#include "ub320i_stream.h"
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t ub320i_crypto_pipeline_u8;
#endif

#ifdef __KERNEL__
typedef void (*ub320i_crypto_pipeline_record_fn)(
		void *context,
		const ub320i_stream_u8 record[UB320I_STREAM_RECORD_SIZE]);

struct ub320i_crypto_pipeline {
	struct ub320i_bulk_framer framer;
	const struct ub320i_crypto_session *session;
	ub320i_crypto_pipeline_record_fn record;
	void *record_context;
	ub320i_stream_u8 transformed[UB320I_STREAM_RECORD_SIZE];
	size_t records_emitted;
	size_t records_dropped;
	int last_error;
	bool initialized;
};

/* Callback used by the framer; data is copied before it is transformed. */
static inline void
ub320i_crypto_pipeline_emit_framed(
		void *context,
		const ub320i_framer_u8 raw[UB320I_BULK_RECORD_SIZE])
{
	struct ub320i_crypto_pipeline *pipeline = context;
	int ret;

	if (pipeline->last_error)
		return;
	if (!pipeline->session || !pipeline->session->initialized) {
		pipeline->last_error = -ENOKEY;
		return;
	}
	if (raw[0] != UB320I_BULK_RECORD_SYNC) {
		pipeline->last_error = -EBADMSG;
		return;
	}

	memcpy(pipeline->transformed, raw, UB320I_STREAM_RECORD_SIZE);

	/*
	 * The vendor type-0x11 path normalizes the captured C7 sync marker to
	 * MPEG-TS sync 47 before applying the overlapping AES record transform.
	 * The transform itself preserves bytes 0..6.
	 */
	pipeline->transformed[0] &= 0x7fu;
	ret = ub320i_stream_transform_type11_aes(
			&pipeline->session->packet_aes,
			pipeline->transformed, pipeline->transformed, 1);
	if (ret) {
		pipeline->last_error = ret;
		memzero_explicit(pipeline->transformed,
				 sizeof(pipeline->transformed));
		return;
	}

	pipeline->record(pipeline->record_context, pipeline->transformed);
	pipeline->records_emitted++;
	memzero_explicit(pipeline->transformed, sizeof(pipeline->transformed));
}

/*
 * Bind a previously derived session to a record consumer. The pipeline does
 * not own the session; keep it alive until after this pipeline is destroyed.
 */
static inline int
ub320i_crypto_pipeline_init(
		struct ub320i_crypto_pipeline *pipeline,
		const struct ub320i_crypto_session *session,
		ub320i_crypto_pipeline_record_fn record,
		void *record_context)
{
	if (!pipeline || !session || !session->initialized || !record)
		return -EINVAL;

	memset(pipeline, 0, sizeof(*pipeline));
	ub320i_bulk_framer_init(&pipeline->framer);
	pipeline->session = session;
	pipeline->record = record;
	pipeline->record_context = record_context;
	pipeline->initialized = true;
	return 0;
}

/* Feed one arbitrary-sized bulk completion; return a sticky pipeline error. */
static inline int
ub320i_crypto_pipeline_push(
		struct ub320i_crypto_pipeline *pipeline,
		const ub320i_stream_u8 *data, size_t length)
{
	int ret;

	if (!pipeline || !pipeline->initialized)
		return -EINVAL;
	if (pipeline->last_error)
		return pipeline->last_error;

	ret = ub320i_bulk_framer_push(
			&pipeline->framer, data, length,
			ub320i_crypto_pipeline_emit_framed, pipeline);
	if (ret)
		pipeline->last_error = ret;
	return pipeline->last_error;
}

/* Signature-compatible with ub320i_bulk_urb_data_fn. */
static inline int
ub320i_crypto_pipeline_urb_data(
		void *context, const ub320i_stream_u8 *data, size_t length)
{
	return ub320i_crypto_pipeline_push(context, data, length);
}

/* Drop and count any incomplete final record; never pad or emit it. */
static inline size_t
ub320i_crypto_pipeline_finish(struct ub320i_crypto_pipeline *pipeline)
{
	size_t discarded;

	if (!pipeline || !pipeline->initialized)
		return 0;

	discarded = ub320i_bulk_framer_finish(&pipeline->framer);
	return discarded;
}

/* Reset framing/error counters while preserving the borrowed session/callback. */
static inline int
ub320i_crypto_pipeline_reset(struct ub320i_crypto_pipeline *pipeline)
{
	if (!pipeline || !pipeline->initialized)
		return -EINVAL;

	ub320i_bulk_framer_init(&pipeline->framer);
	memzero_explicit(pipeline->transformed,
			 sizeof(pipeline->transformed));
	pipeline->records_emitted = 0;
	pipeline->records_dropped = 0;
	pipeline->last_error = 0;
	return 0;
}

/* Clear private output bytes and break borrowed references on teardown. */
static inline void
ub320i_crypto_pipeline_destroy(struct ub320i_crypto_pipeline *pipeline)
{
	if (!pipeline)
		return;

	memzero_explicit(pipeline, sizeof(*pipeline));
}
#endif /* __KERNEL__ */

#endif /* UB320I_CRYPTO_PIPELINE_H */
