/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_stream.h"

#define TEST_RECORD_COUNT 2u
#define TEST_BLOCKS_PER_RECORD UB320I_STREAM_AES_BLOCK_COUNT
#define TEST_MAX_BLOCKS (TEST_RECORD_COUNT * TEST_BLOCKS_PER_RECORD)

struct mock_encrypt {
	ub320i_stream_u8 inputs[TEST_MAX_BLOCKS][UB320I_STREAM_AES_BLOCK_SIZE];
	unsigned int calls;
	unsigned int fail_on_call;
};

static int mock_encrypt_block(
		void *context,
		const ub320i_stream_u8 input[UB320I_STREAM_AES_BLOCK_SIZE],
		ub320i_stream_u8 output[UB320I_STREAM_AES_BLOCK_SIZE])
{
	struct mock_encrypt *mock = context;
	unsigned int i;
	unsigned int call;

	assert(mock != NULL);
	assert(input != NULL);
	assert(output != NULL);

	call = mock->calls++;
	assert(call < TEST_MAX_BLOCKS);
	memcpy(mock->inputs[call], input, UB320I_STREAM_AES_BLOCK_SIZE);

	if (mock->fail_on_call && mock->calls == mock->fail_on_call)
		return -EIO;

	for (i = 0; i < UB320I_STREAM_AES_BLOCK_SIZE; i++)
		output[i] = (ub320i_stream_u8)(input[i] ^ (0xa5u + i));

	return 0;
}

static void fill_records(ub320i_stream_u8 *records, size_t length)
{
	size_t i;

	for (i = 0; i < length; i++)
		records[i] = (ub320i_stream_u8)(i * 37u + 11u);
}

static void assert_mock_block_output(
		const ub320i_stream_u8 input[UB320I_STREAM_AES_BLOCK_SIZE],
		const ub320i_stream_u8 output[UB320I_STREAM_AES_BLOCK_SIZE],
		unsigned int compare_length)
{
	unsigned int i;

	assert(compare_length <= UB320I_STREAM_AES_BLOCK_SIZE);
	for (i = 0; i < compare_length; i++) {
		const ub320i_stream_u8 expected =
			(ub320i_stream_u8)(input[i] ^ (0xa5u + i));

		assert(output[i] == expected);
	}
}

static void test_layout_and_overlap_for_two_records(void)
{
	ub320i_stream_u8 source[TEST_RECORD_COUNT * UB320I_STREAM_RECORD_SIZE];
	ub320i_stream_u8 destination[TEST_RECORD_COUNT * UB320I_STREAM_RECORD_SIZE];
	struct mock_encrypt mock = { 0 };
	size_t record_index;
	unsigned int call = 0;

	fill_records(source, sizeof(source));
	memset(destination, 0, sizeof(destination));

	assert(ub320i_stream_transform_type11_records(
		source, destination, TEST_RECORD_COUNT,
		mock_encrypt_block, &mock) == 0);
	assert(mock.calls == TEST_MAX_BLOCKS);

	for (record_index = 0; record_index < TEST_RECORD_COUNT;
	     record_index++) {
		const ub320i_stream_u8 *source_record =
			source + record_index * UB320I_STREAM_RECORD_SIZE;
		const ub320i_stream_u8 *destination_record =
			destination + record_index * UB320I_STREAM_RECORD_SIZE;
		unsigned int block_index;

		assert(memcmp(destination_record, source_record,
			      UB320I_STREAM_RECORD_HEADER_SIZE) == 0);

		for (block_index = 0;
		     block_index < UB320I_STREAM_AES_BLOCK_COUNT;
		     block_index++, call++) {
			const size_t offset = UB320I_STREAM_RECORD_HEADER_SIZE +
				block_index * UB320I_STREAM_AES_BLOCK_STRIDE;
			const ub320i_stream_u8 *recorded = mock.inputs[call];

			if (block_index == 0) {
				assert(memcmp(recorded, source_record + offset,
					      UB320I_STREAM_AES_BLOCK_SIZE) == 0);
			} else {
				/* The overlap byte is the prior block's final output. */
				assert(recorded[0] ==
				       (ub320i_stream_u8)(
					       mock.inputs[call - 1][15] ^ (0xa5u + 15u)));
				assert(memcmp(recorded + 1, source_record + offset + 1,
					      UB320I_STREAM_AES_BLOCK_SIZE - 1u) == 0);
			}

			/* The next block overwrites this block's final byte. */
			assert_mock_block_output(
				recorded, destination_record + offset,
				block_index + 1u == UB320I_STREAM_AES_BLOCK_COUNT ?
				UB320I_STREAM_AES_BLOCK_SIZE :
				UB320I_STREAM_AES_BLOCK_SIZE - 1u);
		}
	}

	assert(call == TEST_MAX_BLOCKS);
}

static void test_exact_in_place_matches_out_of_place(void)
{
	ub320i_stream_u8 source[UB320I_STREAM_RECORD_SIZE];
	ub320i_stream_u8 expected[UB320I_STREAM_RECORD_SIZE];
	ub320i_stream_u8 in_place[UB320I_STREAM_RECORD_SIZE];
	struct mock_encrypt out_mock = { 0 };
	struct mock_encrypt in_mock = { 0 };

	fill_records(source, sizeof(source));
	memcpy(in_place, source, sizeof(source));

	assert(ub320i_stream_transform_type11_records(
		source, expected, 1, mock_encrypt_block, &out_mock) == 0);
	assert(ub320i_stream_transform_type11_records(
		in_place, in_place, 1, mock_encrypt_block, &in_mock) == 0);

	assert(memcmp(in_place, expected, sizeof(expected)) == 0);
	assert(memcmp(out_mock.inputs, in_mock.inputs,
		      sizeof(out_mock.inputs)) == 0);
}

static void test_validation_and_callback_failure(void)
{
	ub320i_stream_u8 source[UB320I_STREAM_RECORD_SIZE] = { 0 };
	ub320i_stream_u8 destination[UB320I_STREAM_RECORD_SIZE] = { 0 };
	struct mock_encrypt mock = { .fail_on_call = 5 };

	assert(ub320i_stream_transform_type11_records(
		NULL, NULL, 0, NULL, NULL) == 0);
	assert(ub320i_stream_transform_type11_records(
		NULL, destination, 1, mock_encrypt_block, &mock) == -EINVAL);
	assert(ub320i_stream_transform_type11_records(
		source, NULL, 1, mock_encrypt_block, &mock) == -EINVAL);
	assert(ub320i_stream_transform_type11_records(
		source, destination, 1, NULL, &mock) == -EINVAL);

	assert(ub320i_stream_transform_type11_records(
		source, destination, 1, mock_encrypt_block, &mock) == -EIO);
	assert(mock.calls == 5);
}

static void test_xor_transform_covers_payload_only(void)
{
	ub320i_stream_u8 record[UB320I_STREAM_RECORD_SIZE];
	ub320i_stream_u8 original[UB320I_STREAM_RECORD_SIZE];
	unsigned int i;

	for (i = 0; i < UB320I_STREAM_RECORD_SIZE; i++)
		original[i] = (ub320i_stream_u8)(i * 7u + 3u);
	memcpy(record, original, sizeof(record));

	ub320i_stream_transform_type11_xor(record, 0xa4);
	for (i = 0; i < 4; i++)
		assert(record[i] == original[i]); /* sync + TS header plain */
	for (i = 4; i < UB320I_STREAM_RECORD_SIZE; i++)
		assert(record[i] == (ub320i_stream_u8)(original[i] ^ 0xa4));

	/* Involution: applying the same key again restores the record. */
	ub320i_stream_transform_type11_xor(record, 0xa4);
	assert(memcmp(record, original, sizeof(record)) == 0);

	/* A zero key is the identity. */
	ub320i_stream_transform_type11_xor(record, 0x00);
	assert(memcmp(record, original, sizeof(record)) == 0);
}

int main(void)
{
	test_xor_transform_covers_payload_only();
	test_layout_and_overlap_for_two_records();
	test_exact_in_place_matches_out_of_place();
	test_validation_and_callback_failure();

	puts("UB320-i type-0x11 device-record transform tests: PASS");
	return 0;
}
