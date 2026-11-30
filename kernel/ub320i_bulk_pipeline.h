/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_BULK_PIPELINE_H
#define UB320I_BULK_PIPELINE_H

/*
 * Process-context adapter from bulk URB byte chunks to captured 188-byte
 * device records.
 *
 * This helper is intended to be used as ub320i_bulk_urb_data_fn. The URB
 * adapter invokes that callback on its dedicated ordered workqueue, so the
 * stateful framer is fed serially even when different URBs complete in a
 * different order.
 *
 * The record callback receives a pointer into the framer's internal buffer.
 * It must consume or copy the record before returning and must not retain the
 * pointer. Records are still encrypted/device-format records; this helper
 * does not derive AES keys, decrypt data, or claim MPEG-TS output.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_pipeline_u8;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t ub320i_pipeline_u8;
#endif

#include "ub320i_bulk_framer.h"

typedef void (*ub320i_bulk_pipeline_record_fn)(
		void *context,
		const ub320i_pipeline_u8 record[UB320I_BULK_RECORD_SIZE]);

struct ub320i_bulk_pipeline {
	struct ub320i_bulk_framer framer;
	ub320i_bulk_pipeline_record_fn record;
	void *record_context;
	int last_error;
	bool initialized;
};

static inline void
ub320i_bulk_pipeline_emit(void *context,
			  const ub320i_framer_u8 record[UB320I_BULK_RECORD_SIZE])
{
	struct ub320i_bulk_pipeline *pipeline = context;

	pipeline->record(pipeline->record_context, record);
}

static inline int
ub320i_bulk_pipeline_init(struct ub320i_bulk_pipeline *pipeline,
			  ub320i_bulk_pipeline_record_fn record,
			  void *record_context)
{
	if (!pipeline || !record)
		return -EINVAL;

	memset(pipeline, 0, sizeof(*pipeline));
	ub320i_bulk_framer_init(&pipeline->framer);
	pipeline->record = record;
	pipeline->record_context = record_context;
	pipeline->initialized = true;
	return 0;
}

/*
 * Feed one arbitrary-sized transfer chunk. Calls are serialized by the
 * ordered URB workqueue when this pipeline is used as the URB data callback.
 * A framing error is sticky until reset so an owner can inspect last_error
 * after stopping the reader.
 */
static inline int
ub320i_bulk_pipeline_push(struct ub320i_bulk_pipeline *pipeline,
			  const ub320i_pipeline_u8 *data, size_t length)
{
	int ret;

	if (!pipeline || !pipeline->initialized)
		return -EINVAL;
	if (pipeline->last_error)
		return pipeline->last_error;

	ret = ub320i_bulk_framer_push(&pipeline->framer, data, length,
				      ub320i_bulk_pipeline_emit, pipeline);
	if (ret)
		pipeline->last_error = ret;
	return ret;
}

/* Signature-compatible with ub320i_bulk_urb_data_fn. */
static inline int
ub320i_bulk_pipeline_urb_data(void *context,
			      const ub320i_pipeline_u8 *data,
			      size_t length)
{
	struct ub320i_bulk_pipeline *pipeline = context;

	if (!pipeline)
		return -EINVAL;
	return ub320i_bulk_pipeline_push(pipeline, data, length);
}

/* Discard only an incomplete terminal fragment; never emit a short record. */

static inline size_t
ub320i_bulk_pipeline_finish(struct ub320i_bulk_pipeline *pipeline)
{
	if (!pipeline || !pipeline->initialized)
		return 0;

	return ub320i_bulk_framer_finish(&pipeline->framer);
}

/* Reset framing and error counters while preserving the downstream callback. */
static inline int
ub320i_bulk_pipeline_reset(struct ub320i_bulk_pipeline *pipeline)
{
	if (!pipeline || !pipeline->initialized)
		return -EINVAL;

	ub320i_bulk_framer_init(&pipeline->framer);
	pipeline->last_error = 0;
	return 0;
}

#endif /* UB320I_BULK_PIPELINE_H */
