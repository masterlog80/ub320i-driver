/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CRYPTO_PIPELINE_H
#define UB320I_CRYPTO_PIPELINE_H

/*
 * Offline-capable type-0x11 record pipeline:
 * bulk byte chunks -> 0xC7/188-byte framer -> 0x47 normalization ->
 * mode-selected copy/AES record processing -> caller-owned consumer.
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
#include "ub320i_stream_mode.h"
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#endif

#ifdef __KERNEL__
typedef void (*ub320i_crypto_pipeline_record_fn)(
		void *context,
		const ub320i_stream_u8 record[UB320I_STREAM_RECORD_SIZE]);

struct ub320i_crypto_pipeline {
	struct ub320i_bulk_framer framer;
	const struct ub320i_crypto_session *session;
	enum ub320i_stream_transform_mode transform_mode;
	ub320i_crypto_pipeline_record_fn record;
	void *record_context;
	ub320i_stream_u8 transformed[UB320I_STREAM_RECORD_SIZE];
	size_t records_emitted;
	int last_error;
	bool initialized;
};

/* AES callback passed to the portable mode-aware record processor. */
static inline int
ub320i_crypto_pipeline_apply_aes(
		void *context,
		ub320i_mode_u8 record[UB320I_STREAM_MODE_RECORD_SIZE])
{
	const struct ub320i_crypto_session *session = context;

	if (!session || !session->initialized)
		return -ENOKEY;

	return ub320i_stream_transform_type11_aes(
			&session->packet_aes, record, record, 1);
}

static inline int
ub320i_crypto_pipeline_apply_xor(void *context,
				 ub320i_stream_u8 record[UB320I_STREAM_RECORD_SIZE])
{
	const struct ub320i_crypto_session *session = context;

	if (!session || !session->initialized)
		return -ENOKEY;

	/* The key is the value of the last 0x13 parameter slot (see docs). */
	ub320i_stream_transform_type11_xor(
		record, session->parameter_high[UB320I_CRYPTO_PARAMETER_COUNT - 1u]);
	return 0;
}

/* Callback used by the framer; the selected branch owns record processing. */
static inline void
ub320i_crypto_pipeline_emit_framed(
		void *context,
		const ub320i_framer_u8 raw[UB320I_BULK_RECORD_SIZE])
{
	struct ub320i_crypto_pipeline *pipeline = context;
	ub320i_stream_record_transform_fn transform = NULL;
	int ret;

	if (pipeline->last_error)
		return;
	if (pipeline->transform_mode == UB320I_STREAM_TRANSFORM_TYPE11_AES)
		transform = ub320i_crypto_pipeline_apply_aes;
	else if (pipeline->transform_mode == UB320I_STREAM_TRANSFORM_TYPE11_XOR)
		transform = ub320i_crypto_pipeline_apply_xor;

	ret = ub320i_stream_record_process(
			pipeline->transform_mode, raw, pipeline->transformed,
			transform, (void *)pipeline->session);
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
 * Bind the selected packet branch to a record consumer. AES mode borrows a
 * derived session; copy mode does not require one. Any supplied session remains
 * caller-owned and must outlive this pipeline.
 */
static inline int
ub320i_crypto_pipeline_init(
		struct ub320i_crypto_pipeline *pipeline,
		enum ub320i_stream_transform_mode transform_mode,
		const struct ub320i_crypto_session *session,
		ub320i_crypto_pipeline_record_fn record,
		void *record_context)
{
	if (!pipeline || !record)
		return -EINVAL;
	if (transform_mode != UB320I_STREAM_TRANSFORM_COPY &&
	    transform_mode != UB320I_STREAM_TRANSFORM_TYPE11_AES &&
	    transform_mode != UB320I_STREAM_TRANSFORM_TYPE11_XOR)
		return -EINVAL;
	if (transform_mode != UB320I_STREAM_TRANSFORM_COPY &&
	    (!session || !session->initialized))
		return -ENOKEY;

	memset(pipeline, 0, sizeof(*pipeline));
	ub320i_bulk_framer_init(&pipeline->framer);
	pipeline->session = session;
	pipeline->transform_mode = transform_mode;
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

/* Drop any incomplete final record; never pad or emit it. */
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
