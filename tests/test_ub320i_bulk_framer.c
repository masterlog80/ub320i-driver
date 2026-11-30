/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_bulk_framer.h"

#define TEST_RECORD_COUNT 6u
#define TEST_PARTIAL_TAIL 37u
#define TEST_PREFIX_NOISE 13u

struct record_sink {
	ub320i_framer_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE];
	size_t count;
	int fail_once;
};

static int collect_record(void *context,
			  const ub320i_framer_u8 record[UB320I_BULK_RECORD_SIZE])
{
	struct record_sink *sink = context;

	assert(sink != NULL);
	assert(record != NULL);
	if (sink->fail_once) {
		sink->fail_once = 0;
		return -EIO;
	}

	assert(sink->count < TEST_RECORD_COUNT);
	memcpy(sink->records[sink->count], record, UB320I_BULK_RECORD_SIZE);
	sink->count++;
	return 0;
}

static void fill_test_records(
		ub320i_framer_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE])
{
	size_t record_index;
	size_t byte_index;

	for (record_index = 0; record_index < TEST_RECORD_COUNT;
	     record_index++) {
		for (byte_index = 0; byte_index < UB320I_BULK_RECORD_SIZE;
		     byte_index++) {
			/* Keep 0xC7 out of the body so only sync bytes are markers. */
			records[record_index][byte_index] =
				(ub320i_framer_u8)(
					(record_index * 19u + byte_index * 7u + 31u) %
					UB320I_BULK_RECORD_SYNC);
		}
		records[record_index][0] = UB320I_BULK_RECORD_SYNC;
		records[record_index][1] = (ub320i_framer_u8)(0x02u + record_index);
	}
}

static size_t build_capture_like_stream(
		ub320i_framer_u8 *stream,
		const ub320i_framer_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE],
		const ub320i_framer_u8 *partial_tail)
{
	size_t offset = 0;

	memset(stream, 0x55, TEST_PREFIX_NOISE);
	stream[5] = UB320I_BULK_RECORD_SYNC; /* One isolated false marker. */
	offset += TEST_PREFIX_NOISE;

	memcpy(stream + offset, records[0], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;
	memcpy(stream + offset, records[1], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;
	memcpy(stream + offset, records[2], UB320I_BULK_RECORD_SIZE);
	offset += UB320I_BULK_RECORD_SIZE;

	/* The capture has one extra copy of the preceding record's final block. */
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

	memcpy(stream + offset, partial_tail, TEST_PARTIAL_TAIL);
	offset += TEST_PARTIAL_TAIL;
	return offset;
}

static void feed_in_irregular_chunks(struct ub320i_bulk_framer *framer,
				     const ub320i_framer_u8 *stream,
				     size_t length,
				     ub320i_bulk_record_fn emit,
				     void *emit_context)
{
	static const size_t chunks[] = { 1, 7, 16, 31, 188, 13, 257, 64, 3, 401 };
	size_t offset = 0;
	size_t chunk_index = 0;

	while (offset < length) {
		size_t amount = chunks[chunk_index %
				       (sizeof(chunks) / sizeof(chunks[0]))];

		if (amount > length - offset)
			amount = length - offset;
		assert(ub320i_bulk_framer_push(framer, stream + offset, amount,
					       emit, emit_context) == 0);
		offset += amount;
		chunk_index++;
	}
}

static void test_sync_dedup_and_partial_tail_across_chunks(void)
{
	ub320i_framer_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE];
	ub320i_framer_u8 partial_tail[TEST_PARTIAL_TAIL];
	ub320i_framer_u8 stream[TEST_PREFIX_NOISE +
		TEST_RECORD_COUNT * UB320I_BULK_RECORD_SIZE +
		UB320I_BULK_DUPLICATED_TAIL_SIZE + TEST_PARTIAL_TAIL];
	struct ub320i_bulk_framer framer;
	struct record_sink sink = { 0 };
	size_t stream_length;
	size_t discarded;

	fill_test_records(records);
	memset(partial_tail, 0xc6, sizeof(partial_tail));
	stream_length = build_capture_like_stream(stream, records, partial_tail);

	ub320i_bulk_framer_init(&framer);
	feed_in_irregular_chunks(&framer, stream, stream_length,
				 collect_record, &sink);
	discarded = ub320i_bulk_framer_finish(&framer);

	assert(sink.count == TEST_RECORD_COUNT);
	for (size_t i = 0; i < TEST_RECORD_COUNT; i++)
		assert(memcmp(sink.records[i], records[i],
			      UB320I_BULK_RECORD_SIZE) == 0);

	assert(framer.records_emitted == TEST_RECORD_COUNT);
	assert(framer.duplicated_tail_blocks == 1);
	assert(framer.discarded_bytes == TEST_PREFIX_NOISE +
	       TEST_PARTIAL_TAIL);
	assert(discarded == TEST_PARTIAL_TAIL);
	assert(framer.buffered == 0);
	assert(framer.synchronized == 0);
}

static void test_callback_error_keeps_record_for_retry(void)
{
	ub320i_framer_u8 records[TEST_RECORD_COUNT][UB320I_BULK_RECORD_SIZE];
	ub320i_framer_u8 stream[TEST_RECORD_COUNT * UB320I_BULK_RECORD_SIZE];
	struct ub320i_bulk_framer framer;
	struct record_sink sink = { .fail_once = 1 };

	fill_test_records(records);
	memcpy(stream, records, sizeof(stream));
	ub320i_bulk_framer_init(&framer);

	assert(ub320i_bulk_framer_push(&framer, stream, sizeof(stream),
				       collect_record, &sink) == -EIO);
	assert(sink.count == 0);
	assert(framer.records_emitted == 0);

	/* A zero-length push retries the still-buffered first record. */
	assert(ub320i_bulk_framer_push(&framer, NULL, 0,
				       collect_record, &sink) == 0);
	assert(sink.count == TEST_RECORD_COUNT);
	assert(framer.records_emitted == TEST_RECORD_COUNT);
	ub320i_bulk_framer_finish(&framer);
}

static void test_invalid_arguments_and_noise(void)
{
	ub320i_framer_u8 noise[500];
	struct ub320i_bulk_framer framer;
	struct record_sink sink = { 0 };

	memset(noise, 0x55, sizeof(noise));
	noise[10] = UB320I_BULK_RECORD_SYNC;
	noise[250] = UB320I_BULK_RECORD_SYNC;
	ub320i_bulk_framer_init(&framer);

	assert(ub320i_bulk_framer_push(NULL, noise, sizeof(noise),
				       collect_record, &sink) == -EINVAL);
	assert(ub320i_bulk_framer_push(&framer, noise, sizeof(noise),
				       NULL, &sink) == -EINVAL);
	assert(ub320i_bulk_framer_push(&framer, NULL, 1,
				       collect_record, &sink) == -EINVAL);
	assert(ub320i_bulk_framer_push(&framer, noise, sizeof(noise),
				       collect_record, &sink) == 0);
	assert(sink.count == 0);
	assert(framer.synchronized == 0);
	ub320i_bulk_framer_finish(&framer);
}

int main(void)
{
	test_sync_dedup_and_partial_tail_across_chunks();
	test_callback_error_keeps_record_for_retry();
	test_invalid_arguments_and_noise();

	puts("UB320-i bulk record framer tests: PASS");
	return 0;
}
