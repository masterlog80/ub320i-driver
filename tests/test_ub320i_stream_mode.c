/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_stream_mode.h"

struct fake_transform {
	unsigned int calls;
};

static int fake_aes_transform(
		void *context,
		ub320i_mode_u8 record[UB320I_STREAM_MODE_RECORD_SIZE])
{
	struct fake_transform *fake = context;

	assert(fake != NULL);
	fake->calls++;
	record[7] ^= 0xa5;
	return 0;
}

static void fill_record(
		ub320i_mode_u8 record[UB320I_STREAM_MODE_RECORD_SIZE])
{
	size_t i;

	for (i = 0; i < UB320I_STREAM_MODE_RECORD_SIZE; i++)
		record[i] = (ub320i_mode_u8)(i * 3u + 1u);
	record[0] = UB320I_STREAM_MODE_SYNC;
}

static void test_type11_branch_selection(void)
{
	enum ub320i_stream_transform_mode mode =
		UB320I_STREAM_TRANSFORM_TYPE11_AES;

	assert(ub320i_stream_mode_select(0x11, true, 0, &mode) == 0);
	assert(mode == UB320I_STREAM_TRANSFORM_COPY);

	assert(ub320i_stream_mode_select(0x11, false, 0, &mode) == 0);
	/* The capture and hardware show XOR scrambling, not AES. */
	assert(mode == UB320I_STREAM_TRANSFORM_TYPE11_XOR);
}

static void test_unsupported_paths_are_rejected_without_output_change(void)
{
	enum ub320i_stream_transform_mode mode =
		UB320I_STREAM_TRANSFORM_COPY;

	assert(ub320i_stream_mode_select(0x16, false, 0, &mode) ==
	       -EOPNOTSUPP);
	assert(mode == UB320I_STREAM_TRANSFORM_COPY);

	assert(ub320i_stream_mode_select(0x11, false, 1, &mode) ==
	       -EOPNOTSUPP);
	assert(mode == UB320I_STREAM_TRANSFORM_COPY);

	assert(ub320i_stream_mode_select(0x11, true, 0, NULL) == -EINVAL);
}

static void test_copy_mode_normalizes_sync_without_crypto(void)
{
	ub320i_mode_u8 raw[UB320I_STREAM_MODE_RECORD_SIZE];
	ub320i_mode_u8 output[UB320I_STREAM_MODE_RECORD_SIZE];
	struct fake_transform fake = { 0 };

	fill_record(raw);
	memset(output, 0, sizeof(output));

	assert(ub320i_stream_record_process(
			UB320I_STREAM_TRANSFORM_COPY, raw, output,
			NULL, NULL) == 0);
	assert(output[0] == 0x47);
	assert(memcmp(output + 1, raw + 1, sizeof(output) - 1) == 0);
	assert(fake.calls == 0);
}

static void test_aes_mode_invokes_transform_after_sync_normalization(void)
{
	ub320i_mode_u8 raw[UB320I_STREAM_MODE_RECORD_SIZE];
	ub320i_mode_u8 output[UB320I_STREAM_MODE_RECORD_SIZE];
	struct fake_transform fake = { 0 };

	fill_record(raw);
	memset(output, 0, sizeof(output));

	assert(ub320i_stream_record_process(
			UB320I_STREAM_TRANSFORM_TYPE11_AES, raw, output,
			fake_aes_transform, &fake) == 0);
	assert(output[0] == 0x47);
	assert(output[7] == (ub320i_mode_u8)(raw[7] ^ 0xa5));
	assert(fake.calls == 1);
}

static void test_record_validation_and_missing_transform(void)
{
	ub320i_mode_u8 raw[UB320I_STREAM_MODE_RECORD_SIZE];
	ub320i_mode_u8 output[UB320I_STREAM_MODE_RECORD_SIZE];
	ub320i_mode_u8 before[UB320I_STREAM_MODE_RECORD_SIZE];

	fill_record(raw);
	memset(output, 0x5a, sizeof(output));
	memcpy(before, output, sizeof(before));

	assert(ub320i_stream_record_process(
			UB320I_STREAM_TRANSFORM_TYPE11_AES, raw, output,
			NULL, NULL) == -ENOKEY);
	assert(memcmp(output, before, sizeof(output)) == 0);

	raw[0] = 0x47;
	assert(ub320i_stream_record_process(
			UB320I_STREAM_TRANSFORM_COPY, raw, output,
			NULL, NULL) == -EBADMSG);
	assert(memcmp(output, before, sizeof(output)) == 0);

	fill_record(raw);
	assert(ub320i_stream_record_process(
			(enum ub320i_stream_transform_mode)99, raw, output,
			NULL, NULL) == -EINVAL);
	assert(memcmp(output, before, sizeof(output)) == 0);
}

static void test_xor_mode_requires_transform_and_normalizes_sync(void)
{
	ub320i_mode_u8 raw[UB320I_STREAM_MODE_RECORD_SIZE];
	ub320i_mode_u8 output[UB320I_STREAM_MODE_RECORD_SIZE];
	struct fake_transform fake = { 0 };

	fill_record(raw);
	memset(output, 0xee, sizeof(output));
	assert(ub320i_stream_record_process(
		       UB320I_STREAM_TRANSFORM_TYPE11_XOR, raw, output, NULL,
		       NULL) == -ENOKEY);

	assert(ub320i_stream_record_process(
		       UB320I_STREAM_TRANSFORM_TYPE11_XOR, raw, output,
		       fake_aes_transform, &fake) == 0);
	assert(fake.calls == 1);
	assert(output[0] == 0x47);
	assert(output[1] == raw[1]);
	assert(ub320i_stream_record_process(
		       (enum ub320i_stream_transform_mode)7, raw, output,
		       fake_aes_transform, &fake) == -EINVAL);
}

int main(void)
{
	test_type11_branch_selection();
	test_xor_mode_requires_transform_and_normalizes_sync();
	test_unsupported_paths_are_rejected_without_output_change();
	test_copy_mode_normalizes_sync_without_crypto();
	test_aes_mode_invokes_transform_after_sync_normalization();
	test_record_validation_and_missing_transform();
	puts("UB320-i stream mode and record processing tests: PASS");
	return 0;
}
