/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_bulk_pipeline.h"

#define TEST_RECORD_COUNT 6u
#define TEST_PARTIAL_TAIL 37u

struct pipeline_sink {
	ub320i_pipeline_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE];
	size_t count;
};

static void collect_record(
		void *context,
		const ub320i_pipeline_u8 record[UB320I_BULK_RECORD_SIZE])
{
	struct pipeline_sink *sink = context;

	assert(sink != NULL);
	assert(record != NULL);
	assert(sink->count < TEST_RECORD_COUNT);
	memcpy(sink->records[sink->count], record, UB320I_BULK_RECORD_SIZE);
	sink->count++;
}

static void fill_records(
		ub320i_pipeline_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE])
{
	size_t record_index;
	size_t byte_index;

	for (record_index = 0; record_index < TEST_RECORD_COUNT;
	     record_index++) {
		for (byte_index = 0; byte_index < UB320I_BULK_RECORD_SIZE;
		     byte_index++) {
			records[record_index][byte_index] =
				(ub320i_pipeline_u8)(
					(record_index * 19u + byte_index * 7u + 31u) %
					UB320I_BULK_RECORD_SYNC);
		}
		records[record_index][0] = UB320I_BULK_RECORD_SYNC;
		records[record_index][1] = (ub320i_pipeline_u8)(0x10u + record_index);
	}
}

static size_t build_stream(
		ub320i_pipeline_u8 *stream,
		ub320i_pipeline_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE])
{
	size_t offset = 0;

	memcpy(stream + offset, records[0], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;
	memcpy(stream + offset, records[1], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;
	memcpy(stream + offset, records[2], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;

	/* Match the one captured duplicate-tail discontinuity. */
	memcpy(stream + offset,
	       records[2] + UB320I_BULK_RECORD_SIZE -
	       UB320I_BULK_DUPLICATED_TAIL_SIZE,
	       UB320I_BULK_DUPLICATED_TAIL_SIZE);
	offset += UB320I_BULK_DUPLICATED_TAIL_SIZE;

	memcpy(stream + offset, records[3], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;
	memcpy(stream + offset, records[4], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;
	memcpy(stream + offset, records[5], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;

	memset(stream + offset, 0x66, TEST_PARTIAL_TAIL);
	offset += TEST_PARTIAL_TAIL;
	return offset;
}

static void test_ordered_chunks_emit_records_and_finish_tail(void)
{
	static const size_t chunks[] = { 1, 7, 16, 31, 188, 13, 257, 64, 3, 401 };
	ub320i_pipeline_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE];
	ub320i_pipeline_u8 stream[
		TEST_RECORD_COUNT * UB320I_BULK_RECORD_SIZE +
		UB320I_BULK_DUPLICATED_TAIL_SIZE + TEST_PARTIAL_TAIL];
	struct pipeline_sink sink = { 0 };
	struct ub320i_bulk_pipeline pipeline;
	size_t stream_length;
	size_t offset = 0;
	size_t chunk_index = 0;
	size_t discarded;

	fill_records(records);
	stream_length = build_stream(stream, records);

	assert(ub320i_bulk_pipeline_init(&pipeline, collect_record, &sink) == 0);
	while (offset < stream_length) {
		size_t amount = chunks[chunk_index %
				       (sizeof(chunks) / sizeof(chunks[0]))];

		if (amount > stream_length - offset)
			amount = stream_length - offset;
		assert(ub320i_bulk_pipeline_urb_data(&pipeline, stream + offset,
						     amount) == 0);
		assert(pipeline.last_error == 0);
		offset += amount;
		chunk_index++;
	}

	discarded = ub320i_bulk_pipeline_finish(&pipeline);
	assert(discarded == TEST_PARTIAL_TAIL);
	assert(sink.count == TEST_RECORD_COUNT);
	assert(pipeline.framer.records_emitted == TEST_RECORD_COUNT);
	assert(pipeline.framer.duplicated_tail_blocks == 1);
	assert(pipeline.framer.buffered == 0);

	for (size_t i = 0; i < TEST_RECORD_COUNT; i++)
		assert(memcmp(sink.records[i], records[i],
			      UB320I_BULK_RECORD_SIZE) == 0);
}

static void test_validation_sticky_error_and_reset(void)
{
	struct pipeline_sink sink = { 0 };
	struct ub320i_bulk_pipeline pipeline = { 0 };

	assert(ub320i_bulk_pipeline_init(NULL, collect_record, &sink) == -EINVAL);
	assert(ub320i_bulk_pipeline_init(&pipeline, NULL, &sink) == -EINVAL);
	assert(ub320i_bulk_pipeline_push(&pipeline, NULL, 0) == -EINVAL);

	assert(ub320i_bulk_pipeline_init(&pipeline, collect_record, &sink) == 0);
	assert(ub320i_bulk_pipeline_push(&pipeline, NULL, 1) == -EINVAL);
	assert(pipeline.last_error == -EINVAL);
	assert(ub320i_bulk_pipeline_urb_data(&pipeline, NULL, 0) == -EINVAL);
	assert(ub320i_bulk_pipeline_push(&pipeline, NULL, 0) == -EINVAL);

	assert(ub320i_bulk_pipeline_reset(&pipeline) == 0);
	assert(pipeline.last_error == 0);
	assert(ub320i_bulk_pipeline_push(&pipeline, NULL, 0) == 0);
	assert(ub320i_bulk_pipeline_finish(&pipeline) == 0);
	assert(sink.count == 0);
}

int main(void)
{
	test_ordered_chunks_emit_records_and_finish_tail();
	test_validation_sticky_error_and_reset();

	puts("UB320-i ordered bulk record pipeline tests: PASS");
	return 0;
}
