/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdio.h>

#include "../kernel/ub320i_bulk_framer.h"

#define EXPECTED_RECORDS 18856u
#define EXPECTED_DUPLICATED_TAIL_BLOCKS 1u
#define EXPECTED_DISCARDED_TAIL_BYTES 144u
#define INPUT_CHUNK_SIZE 4096u

struct capture_result {
	size_t records;
};

static int count_record(void *context,
			const ub320i_framer_u8 record[UB320I_BULK_RECORD_SIZE])
{
	struct capture_result *result = context;

	if (!result || !record || record[0] != UB320I_BULK_RECORD_SYNC)
		return -EINVAL;

	result->records++;
	return 0;
}

int main(void)
{
	struct ub320i_bulk_framer framer;
	struct capture_result result = { 0 };
	ub320i_framer_u8 chunk[INPUT_CHUNK_SIZE];
	size_t read_length;
	size_t discarded;

	ub320i_bulk_framer_init(&framer);

	while ((read_length = fread(chunk, 1, sizeof(chunk), stdin)) != 0) {
		int ret = ub320i_bulk_framer_push(
			&framer, chunk, read_length, count_record, &result);

		if (ret) {
			fprintf(stderr, "bulk framer rejected capture data: %d\n",
				ret);
			return 1;
		}
	}

	if (ferror(stdin)) {
		fprintf(stderr, "failed reading capture bytes from stdin\n");
		return 1;
	}

	discarded = ub320i_bulk_framer_finish(&framer);
	if (result.records != EXPECTED_RECORDS ||
	    framer.duplicated_tail_blocks !=
		    EXPECTED_DUPLICATED_TAIL_BLOCKS ||
	    discarded != EXPECTED_DISCARDED_TAIL_BYTES ||
	    framer.discarded_bytes != EXPECTED_DISCARDED_TAIL_BYTES) {
		fprintf(stderr,
			"capture mismatch: records=%zu duplicate_blocks=%zu "
			"discarded=%zu total_discarded=%zu\n",
			result.records, framer.duplicated_tail_blocks,
			discarded, framer.discarded_bytes);
		return 1;
	}

	printf("UB320-i real capture framing: PASS "
	       "(%zu records, %zu duplicate tail block, %zu trailing bytes)\n",
	       result.records, framer.duplicated_tail_blocks, discarded);
	return 0;
}
