/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/ub320i_ts_packet.h"

static void make_payload_packet(ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE])
{
	memset(packet, 0xff, UB320I_TS_PACKET_SIZE);
	packet[0] = UB320I_TS_SYNC_BYTE;
	packet[1] = 0x40u | 0x01u;
	packet[2] = 0x23u;
	packet[3] = 0x10u | 0x05u;
}

static void test_payload_only_packet(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;

	make_payload_packet(packet);
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == 0);
	assert(info.pid == 0x0123u);
	assert(info.continuity_counter == 5u);
	assert(info.payload_unit_start_indicator == 1u);
	assert(info.transport_error_indicator == 0u);
	assert(info.has_payload == 1u);
	assert(info.has_adaptation == 0u);
	assert(info.payload_offset == 4u);
	assert(info.payload_length == 184u);
}

static void test_adaptation_and_payload(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;

	memset(packet, 0xff, sizeof(packet));
	packet[0] = UB320I_TS_SYNC_BYTE;
	packet[1] = 0x80u | 0x1fu;
	packet[2] = 0xffu;
	packet[3] = 0x30u | 0x0au;
	packet[4] = 7u;
	packet[5] = 0x10u; /* PCR flag */
	memset(packet + 6, 0, 6);

	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == 0);
	assert(info.pid == UB320I_TS_NULL_PID);
	assert(info.transport_error_indicator == 1u);
	assert(info.scrambling_control == 0u);
	assert(info.has_payload == 1u);
	assert(info.has_adaptation == 1u);
	assert(info.adaptation_flags == 0x10u);
	assert(info.payload_offset == 12u);
	assert(info.payload_length == 176u);
}

static void test_adaptation_only_packet(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;

	memset(packet, 0, sizeof(packet));
	packet[0] = UB320I_TS_SYNC_BYTE;
	packet[3] = 0x20u | 0x0fu;
	packet[4] = 183u;
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == 0);
	assert(info.has_payload == 0u);
	assert(info.has_adaptation == 1u);
	assert(info.payload_offset == UB320I_TS_PACKET_SIZE);
	assert(info.payload_length == 0u);
}

static void test_rejects_invalid_framing_and_reserved_control(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;

	make_payload_packet(packet);
	memset(&info, 0x5a, sizeof(info));
	assert(ub320i_ts_packet_parse(packet, 187u, &info) == -EMSGSIZE);
	assert(ub320i_ts_packet_parse(packet, 189u, &info) == -EMSGSIZE);
	packet[0] = 0xc7u;
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EBADMSG);
	packet[0] = UB320I_TS_SYNC_BYTE;
	packet[3] = 0x05u;
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EPROTO);
}

static void test_rejects_malformed_adaptation_lengths(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;

	memset(packet, 0, sizeof(packet));
	packet[0] = UB320I_TS_SYNC_BYTE;
	packet[3] = 0x30u;
	packet[4] = 183u; /* AFC=3 must leave at least one payload byte. */
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EBADMSG);

	packet[3] = 0x20u;
	packet[4] = 182u; /* AFC=2 consumes the complete remainder. */
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EBADMSG);

	packet[3] = 0x30u;
	packet[4] = 184u;
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EBADMSG);
}

static void test_rejects_truncated_optional_adaptation_fields(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;

	memset(packet, 0xff, sizeof(packet));
	packet[0] = UB320I_TS_SYNC_BYTE;
	packet[3] = 0x30u;
	packet[4] = 1u;
	packet[5] = 0x10u; /* PCR requires six bytes, none remain. */
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EBADMSG);
}

static void test_output_unchanged_on_error(void)
{
	ub320i_ts_u8 packet[UB320I_TS_PACKET_SIZE];
	struct ub320i_ts_packet_info info;
	struct ub320i_ts_packet_info before;

	make_payload_packet(packet);
	memset(&info, 0xa5, sizeof(info));
	before = info;
	packet[0] = 0;
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), &info) == -EBADMSG);
	assert(memcmp(&info, &before, sizeof(info)) == 0);
	assert(ub320i_ts_packet_parse(NULL, sizeof(packet), &info) == -EINVAL);
	assert(ub320i_ts_packet_parse(packet, sizeof(packet), NULL) == -EINVAL);
}

int main(void)
{
	test_payload_only_packet();
	test_adaptation_and_payload();
	test_adaptation_only_packet();
	test_rejects_invalid_framing_and_reserved_control();
	test_rejects_malformed_adaptation_lengths();
	test_rejects_truncated_optional_adaptation_fields();
	test_output_unchanged_on_error();

	puts("UB320-i MPEG-TS packet parser tests: PASS");
	return 0;
}
