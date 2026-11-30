/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>

#include "../kernel/ub320i_firmware.h"

static void test_captured_firmware_segments(void)
{
	static const struct ub320i_fw_segment expected[] = {
		{ 0xab, 0x0000, 0x0c00 },
		{ 0xab, 0x2000, 0x0400 },
		{ 0xab, 0x2800, 0x1000 },
		{ 0xac, 0x3800, 0x0800 },
	};
	unsigned int i;
	unsigned int total = 0;

	assert(UB320I_FIRMWARE_SIZE == 0x4000u);
	assert(UB320I_FIRMWARE_WINDEX == 0x55dcu);
	assert(UB320I_FW_SEGMENT_COUNT ==
	       sizeof(expected) / sizeof(expected[0]));

	for (i = 0; i < UB320I_FW_SEGMENT_COUNT; i++) {
		const struct ub320i_fw_segment *segment = &ub320i_fw_segments[i];

		assert(segment->request == expected[i].request);
		assert(segment->offset == expected[i].offset);
		assert(segment->length == expected[i].length);
		assert(segment->length != 0);
		assert((unsigned int)segment->offset + segment->length <=
		       UB320I_FIRMWARE_SIZE);
		if (i)
			assert((unsigned int)expected[i - 1].offset +
			       expected[i - 1].length <= segment->offset);
		total += segment->length;
	}

	assert(total == 0x2800u); /* 10 KiB transferred from a 16 KiB image. */
}

int main(void)
{
	test_captured_firmware_segments();
	puts("UB320-i firmware segment layout tests: PASS");
	return 0;
}
