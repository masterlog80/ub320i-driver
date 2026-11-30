/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>

#include "../kernel/ub320i_stream_mode.h"

static void test_type11_branch_selection(void)
{
	enum ub320i_stream_transform_mode mode =
		UB320I_STREAM_TRANSFORM_TYPE11_AES;

	assert(ub320i_stream_mode_select(0x11, true, 0, &mode) == 0);
	assert(mode == UB320I_STREAM_TRANSFORM_COPY);

	assert(ub320i_stream_mode_select(0x11, false, 0, &mode) == 0);
	assert(mode == UB320I_STREAM_TRANSFORM_TYPE11_AES);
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

int main(void)
{
	test_type11_branch_selection();
	test_unsupported_paths_are_rejected_without_output_change();
	puts("UB320-i stream mode selection tests: PASS");
	return 0;
}
