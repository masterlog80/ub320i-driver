// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * CPU-only UB320-i AES/seed known-answer test module.
 *
 * This module has no USB ID table, USB calls, hardware access, or dependency
 * on the tuner being connected. It uses deterministic synthetic test inputs
 * plus a local CSPRNG smoke test; no generated session key is logged.
 */
#include <crypto/aes.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "ub320i_crypto.h"
#include "ub320i_crypto_session.h"
#include "ub320i_crypto_pipeline.h"
#include "ub320i_crypto_session_transport.h"
#include "ub320i_stream.h"


#define UB320I_KAT_PARAMETER_REQUEST_COUNT 20u

struct ub320i_crypto_parameter_kat_mock {
	struct ub320i_control_request requests[
			UB320I_KAT_PARAMETER_REQUEST_COUNT];
	unsigned int request_count;
	unsigned int delay_count;
	unsigned int delay_total_ms;
	bool fail_all;
};

static int ub320i_crypto_parameter_kat_control_in(
		void *context,
		const struct ub320i_control_request *request,
		u8 *response, u16 response_capacity)
{
	struct ub320i_crypto_parameter_kat_mock *mock = context;

	if (!mock || !request || !response || response_capacity < 1u ||
	    request->request != UB320I_REQ_PARAMETER_WRITE ||
	    request->index != 0 || request->length != 1)
		return -EINVAL;
	if (mock->request_count >= ARRAY_SIZE(mock->requests))
		return -ENOSPC;

	mock->requests[mock->request_count++] = *request;
	response[0] = mock->fail_all ? 0x00 : UB320I_I2C_STATUS_OK;
	return 1;
}

static void ub320i_crypto_parameter_kat_delay(
		void *context, unsigned int milliseconds)
{
	struct ub320i_crypto_parameter_kat_mock *mock = context;

	if (!mock)
		return;
	mock->delay_count++;
	mock->delay_total_ms += milliseconds;
}

/*
 * Exercise the session -> 0x13 transport bridge using only a mock callback.
 * No USB device is opened and the helper is not called from driver probe.
 */
static int ub320i_crypto_session_parameter_transport_kat(
		const struct ub320i_crypto_session *session,
		const u8 expected_high[UB320I_CRYPTO_PARAMETER_COUNT],
		const u8 expected_low[UB320I_CRYPTO_PARAMETER_COUNT])
{
	struct ub320i_crypto_parameter_kat_mock mock = { };
	struct ub320i_transport_io io = {
		.context = &mock,
		.control_in = ub320i_crypto_parameter_kat_control_in,
		.delay_ms = ub320i_crypto_parameter_kat_delay,
	};
	unsigned int i;
	int ret;

	ret = ub320i_crypto_session_initialize_parameters(&io, session);
	if (ret || mock.request_count != UB320I_KAT_PARAMETER_REQUEST_COUNT ||
	    mock.delay_count != 1 || mock.delay_total_ms != 30)
		return -EINVAL;

	for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
		u16 expected = ((u16)expected_high[i] << 8) | expected_low[i];
		const struct ub320i_control_request *request =
			&mock.requests[i];

		if (request->request != UB320I_REQ_PARAMETER_WRITE ||
		    request->value != expected || request->index != 0 ||
		    request->length != 1)
			return -EINVAL;
	}

	for (; i < UB320I_KAT_PARAMETER_REQUEST_COUNT; i++) {
		u16 expected = ((u16)expected_high[
				UB320I_CRYPTO_PARAMETER_COUNT - 1u] << 8) | 0x1e;
		const struct ub320i_control_request *request =
			&mock.requests[i];

		if (request->request != UB320I_REQ_PARAMETER_WRITE ||
		    request->value != expected || request->index != 0 ||
		    request->length != 1)
			return -EINVAL;
	}

	/* A failed first word must exhaust its retries and stop the sequence. */
	memset(&mock, 0, sizeof(mock));
	mock.fail_all = true;
	ret = ub320i_crypto_session_initialize_parameters(&io, session);
	if (ret != -EREMOTEIO ||
	    mock.request_count != UB320I_RETRY_MAX_ATTEMPTS ||
	    mock.delay_count != UB320I_RETRY_MAX_ATTEMPTS ||
	    mock.delay_total_ms != 30u +
		(UB320I_RETRY_MAX_ATTEMPTS - 1u) * UB320I_RETRY_DELAY_MS)
		return -EINVAL;

	for (i = 0; i < mock.request_count; i++) {
		if (mock.requests[i].request != UB320I_REQ_PARAMETER_WRITE ||
		    mock.requests[i].value !=
			    (((u16)expected_high[0] << 8) | expected_low[0]) ||
		    mock.requests[i].index != 0 ||
		    mock.requests[i].length != 1)
			return -EINVAL;
	}

	return 0;
}

struct ub320i_crypto_pipeline_kat_context {
	const u8 *expected_record;
	unsigned int records;
	bool failed;
};

static void ub320i_crypto_pipeline_kat_record(
		void *context,
		const ub320i_stream_u8 record[UB320I_STREAM_RECORD_SIZE])
{
	struct ub320i_crypto_pipeline_kat_context *kat = context;
	unsigned int i;

	for (i = 0; i < UB320I_STREAM_RECORD_SIZE; i++) {
		u8 expected = i == 0 ? 0x47 : kat->expected_record[i];

		if (record[i] != expected)
			kat->failed = true;
	}
	kat->records++;
}

static int __init ub320i_crypto_kat_init(void)
{
	static const u8 aes_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 plaintext[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
		0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
	};
	static const u8 expected_ciphertext[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
		0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a,
	};
	static const u8 expected_round10[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x13, 0x11, 0x1d, 0x7f, 0xe3, 0x94, 0x4a, 0x17,
		0xf3, 0x07, 0xa7, 0x8b, 0x4d, 0x2b, 0x30, 0xc5,
	};
	static const u8 ap_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 pc_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
		0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
	};
	static const u8 device_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
		0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
	};
	static const u8 expected_seed[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x4d, 0x0c, 0xbd, 0xfe, 0xc9, 0xb6, 0xd3, 0xaa,
		0x5e, 0x5b, 0x4a, 0xd2, 0x31, 0x01, 0x21, 0x14,
	};
	static const u8 expected_high[UB320I_CRYPTO_PARAMETER_COUNT] = {
		0xb2, 0x30, 0xbd, 0x7f, 0x93, 0x6d, 0xcb, 0x55,
		0x7a, 0xda, 0x52, 0x4b, 0x8c, 0x80, 0x84, 0x28,
	};
	static const u8 expected_low[UB320I_CRYPTO_PARAMETER_COUNT] = {
		0x00, 0x10, 0x08, 0x18, 0x04, 0x14, 0x0c, 0x1c,
		0x02, 0x12, 0x0a, 0x1a, 0x06, 0x16, 0x0e, 0x1e,
	};
	static const u8 ub320i_pc_session_key[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 expected_ub320i_device_info[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x1b, 0x80, 0xb3, 0x20, 0xef, 0x00, 0xee, 0xfb,
	};
	static const u8 expected_ub320i_seed[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x26, 0xbb, 0xd3, 0x2f, 0xda, 0xf9, 0x5f, 0x9d,
		0xd0, 0x5f, 0x38, 0xd7, 0x0f, 0x23, 0x4a, 0x01,
	};
	static const u8 expected_ub320i_high[UB320I_CRYPTO_PARAMETER_COUNT] = {
		0x64, 0xdd, 0xcb, 0xf4, 0x5b, 0x9f, 0xfa, 0xb9,
		0x0b, 0xfa, 0x1c, 0xeb, 0xf0, 0xc4, 0x52, 0x80,
	};
	static const u8 session_plaintext[UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 expected_session_ciphertext[
			UB320I_CRYPTO_AES128_KEY_SIZE] = {
		0x88, 0xe1, 0x6f, 0x62, 0x7f, 0x14, 0xb5, 0x09,
		0xd5, 0x6c, 0x42, 0x68, 0xa5, 0xce, 0x9b, 0xfe,
	};
	static const u8 expected_record[UB320I_STREAM_RECORD_SIZE] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x46, 0x34, 0x9d, 0x1f, 0xe2, 0x70, 0x52, 0xc8, 0xfb,
		0xa7, 0x6f, 0x44, 0x94, 0x7f, 0x5a, 0x90, 0xdb, 0xc3, 0x87, 0x88, 0x9c, 0x38, 0x35, 0x95, 0xc1,
		0x05, 0xf3, 0xde, 0xfc, 0x4c, 0xa0, 0xa5, 0xd3, 0x27, 0x87, 0x54, 0x10, 0xbf, 0x28, 0xb8, 0x0f,
		0x0d, 0xfd, 0x99, 0x04, 0xd0, 0xe6, 0xa0, 0x0b, 0x43, 0x7e, 0xc3, 0xc4, 0x3d, 0xdb, 0x3d, 0x2a,
		0x5e, 0x3a, 0x66, 0xdf, 0xe5, 0x56, 0xea, 0xe4, 0xca, 0x0a, 0xa0, 0x41, 0x7a, 0x9b, 0x2e, 0x95,
		0xac, 0x0a, 0x9c, 0x00, 0x3b, 0x47, 0x09, 0x27, 0x9f, 0x9a, 0x02, 0xfa, 0xf1, 0xcd, 0xad, 0x2d,
		0x2c, 0x9a, 0x46, 0x3c, 0xc7, 0x58, 0x87, 0x9f, 0xf0, 0xb6, 0x5a, 0x63, 0x6e, 0x3e, 0x23, 0xb9,
		0xfd, 0xcc, 0x3e, 0x90, 0xdd, 0xa3, 0x05, 0xe3, 0xe2, 0x2c, 0xda, 0x86, 0xfe, 0xf6, 0x5b, 0x0c,
		0x02, 0x39, 0x50, 0x34, 0xc2, 0xd6, 0x10, 0x36, 0x2d, 0x45, 0x16, 0x3a, 0xe9, 0x60, 0xc5, 0x95,
		0xd2, 0x0d, 0x8b, 0xfd, 0xe1, 0xb4, 0xb7, 0x84, 0xdb, 0x4b, 0x1e, 0xcb, 0x4d, 0x09, 0x12, 0x38,
		0xc1, 0xba, 0x4b, 0xdb, 0x31, 0x94, 0xe9, 0xed, 0x30, 0x77, 0x65, 0xdd, 0x1c, 0x53, 0x7e, 0x17,
		0x65, 0x6a, 0xb1, 0xec, 0x7d, 0xdc, 0xab, 0x2b, 0xed, 0x1f, 0xd6, 0x01,
	};
	static u8 test_record[UB320I_STREAM_RECORD_SIZE];
	static u8 transformed_record[UB320I_STREAM_RECORD_SIZE];
	struct crypto_aes_ctx *aes = NULL;
	struct crypto_aes_ctx *packet_aes = NULL;
	struct ub320i_crypto_session *session = NULL;
	struct ub320i_crypto_pipeline *crypto_pipeline = NULL;
	struct ub320i_crypto_pipeline_kat_context pipeline_kat = { };
	u8 *pipeline_input = NULL;
	ub320i_crypto_u8 device_info[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 session_ciphertext[UB320I_CRYPTO_AES128_KEY_SIZE];
	u16 first_parameter, final_parameter, repeat_parameter;
	u8 round10[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 ciphertext[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 mixed_seed[UB320I_CRYPTO_AES128_KEY_SIZE];
	u8 high[UB320I_CRYPTO_PARAMETER_COUNT];
	unsigned int i;
	int ret;

	/* Keep the module-init stack frame below the kernel 1 KiB threshold. */
	aes = kzalloc(sizeof(*aes), GFP_KERNEL);
	if (!aes)
		return -ENOMEM;
	packet_aes = kzalloc(sizeof(*packet_aes), GFP_KERNEL);
	if (!packet_aes) {
		ret = -ENOMEM;
		goto out_error;
	}
	session = kzalloc(sizeof(*session), GFP_KERNEL);
	if (!session) {
		ret = -ENOMEM;
		goto out_error;
	}

	ret = ub320i_crypto_aes128_round10_key(aes_key, round10);
	if (ret)
		goto out_error;
	if (memcmp(round10, expected_round10, sizeof(expected_round10))) {
		ret = -EINVAL;
		goto out_error;
	}

	ret = aes_expandkey(aes, aes_key, AES_KEYSIZE_128);
	if (ret)
		goto out_error;
	aes_encrypt(aes, ciphertext, plaintext);
	memzero_explicit(aes, sizeof(*aes));
	if (memcmp(ciphertext, expected_ciphertext, sizeof(expected_ciphertext))) {
		ret = -EINVAL;
		goto out_error;
	}

	ret = ub320i_crypto_derive_mixed_seed(ap_key, pc_key, device_key,
					      mixed_seed);
	if (ret)
		goto out_error;
	if (memcmp(mixed_seed, expected_seed, sizeof(expected_seed))) {
		ret = -EINVAL;
		goto out_error;
	}

	ret = ub320i_crypto_seed_to_parameter_high_bytes(mixed_seed, high);
	if (ret)
		goto out_error;
	if (memcmp(high, expected_high, sizeof(expected_high))) {
		ret = -EINVAL;
		goto out_error;
	}

	for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
		if (ub320i_crypto_parameter_low_byte(i) != expected_low[i]) {
			ret = -EINVAL;
			goto out_error;
		}
	}

	/*
	 * Deterministic vector for the captured UB320-i identity block and the
	 * documented default AP key. The PC/session key is synthetic (00..0F);
	 * no host-specific identifier or generated runtime key is involved.
	 */
	ret = ub320i_crypto_build_ub320i_device_info(
		UB320I_CRYPTO_WARM_VENDOR_ID, UB320I_CRYPTO_WARM_PRODUCT_ID,
		device_info);
	if (ret)
		goto out_error;
	if (memcmp(device_info, expected_ub320i_device_info,
		   sizeof(expected_ub320i_device_info))) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = ub320i_crypto_build_ub320i_device_info(
		0x1738, 0x5211, device_info);
	if (ret != -ENODEV) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = ub320i_crypto_session_derive(
		session, ub320i_crypto_default_ap_key, ub320i_pc_session_key,
		device_info);
	if (ret)
		goto out_error;
	if (memcmp(session->parameter_high, expected_ub320i_high,
		   sizeof(expected_ub320i_high))) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = ub320i_crypto_derive_mixed_seed(
		ub320i_crypto_default_ap_key, ub320i_pc_session_key,
		expected_ub320i_device_info, mixed_seed);
	if (ret)
		goto out_error;
	if (memcmp(mixed_seed, expected_ub320i_seed,
		   sizeof(expected_ub320i_seed))) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = ub320i_crypto_session_parameter(session, 0, &first_parameter);
	if (ret || first_parameter !=
	    (((u16)expected_ub320i_high[0] << 8) | 0x00)) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = ub320i_crypto_session_parameter(
		session, UB320I_CRYPTO_PARAMETER_COUNT - 1u, &final_parameter);
	if (ret)
		goto out_error;
	ret = ub320i_crypto_session_repeat_parameter(session, &repeat_parameter);
	if (ret || final_parameter != repeat_parameter ||
	    final_parameter != (((u16)expected_ub320i_high[
			UB320I_CRYPTO_PARAMETER_COUNT - 1u] << 8) | 0x1e)) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = ub320i_crypto_session_parameter_transport_kat(
		session, expected_ub320i_high, expected_low);
	if (ret)
		goto out_error;
	aes_encrypt(&session->packet_aes, session_ciphertext, session_plaintext);
	if (memcmp(session_ciphertext, expected_session_ciphertext,
		   sizeof(expected_session_ciphertext))) {
		ret = -EINVAL;
		goto out_error;
	}

	/*
	 * Build the expected result independently of the framing path by
	 * applying the already-tested record transform directly to one normalized
	 * synthetic record using this session's own AES context.
	 */
	for (i = 0; i < UB320I_STREAM_RECORD_SIZE; i++)
		test_record[i] = (u8)i;
	test_record[0] = 0x47;
	ret = ub320i_stream_transform_type11_aes(
		&session->packet_aes, test_record, transformed_record, 1);
	if (ret)
		goto out_error;

	/*
	 * Verify three captured-format 0xC7 records can be framed across a
	 * chunk boundary, normalized to 0x47 and passed through the same AES
	 * transform before reaching a synchronous record consumer.
	 */
	crypto_pipeline = kzalloc(sizeof(*crypto_pipeline), GFP_KERNEL);
	pipeline_input = kmalloc(3u * UB320I_STREAM_RECORD_SIZE, GFP_KERNEL);
	if (!crypto_pipeline || !pipeline_input) {
		ret = -ENOMEM;
		goto out_error;
	}
	for (i = 0; i < 3; i++) {
		unsigned int j;

		for (j = 0; j < UB320I_STREAM_RECORD_SIZE; j++)
			pipeline_input[i * UB320I_STREAM_RECORD_SIZE + j] = (u8)j;
		pipeline_input[i * UB320I_STREAM_RECORD_SIZE] =
			UB320I_BULK_RECORD_SYNC;
	}
	pipeline_kat.expected_record = transformed_record;
	ret = ub320i_crypto_pipeline_init(
		crypto_pipeline, session, ub320i_crypto_pipeline_kat_record,
		&pipeline_kat);
	if (ret)
		goto out_error;
	ret = ub320i_crypto_pipeline_push(
		crypto_pipeline, pipeline_input, 2u * UB320I_STREAM_RECORD_SIZE + 1u);
	if (ret)
		goto out_error;
	ret = ub320i_crypto_pipeline_push(
		crypto_pipeline, pipeline_input + 2u * UB320I_STREAM_RECORD_SIZE + 1u,
		UB320I_STREAM_RECORD_SIZE - 1u);
	if (ret || pipeline_kat.failed || pipeline_kat.records != 3 ||
	    ub320i_crypto_pipeline_finish(crypto_pipeline) != 0) {
		ret = -EINVAL;
		goto out_error;
	}
	ub320i_crypto_pipeline_destroy(crypto_pipeline);
	kfree_sensitive(crypto_pipeline);
	crypto_pipeline = NULL;
	kfree_sensitive(pipeline_input);
	pipeline_input = NULL;
	ub320i_crypto_session_destroy(session);

	/*
	 * Exercise the production CSPRNG initializer without a USB device.
	 * Only derived state is checked; the generated 16-byte input is never
	 * copied to test output, logged, or retained by the helper.
	 */
	ret = ub320i_crypto_session_init(
		session, UB320I_CRYPTO_WARM_VENDOR_ID,
		UB320I_CRYPTO_WARM_PRODUCT_ID);
	if (ret || !session->initialized) {
		ret = -EINVAL;
		goto out_error;
	}
	for (i = 0; i < UB320I_CRYPTO_PARAMETER_COUNT; i++) {
		ret = ub320i_crypto_session_parameter(session, i, &first_parameter);
		if (ret || (first_parameter & 0xffu) !=
		    ub320i_crypto_parameter_low_byte(i)) {
			ret = -EINVAL;
			goto out_error;
		}
	}
	ret = ub320i_crypto_session_repeat_parameter(session, &repeat_parameter);
	if (ret || (repeat_parameter & 0xffu) != 0x1e) {
		ret = -EINVAL;
		goto out_error;
	}
	aes_encrypt(&session->packet_aes, session_ciphertext, session_plaintext);
	ub320i_crypto_session_destroy(session);
	ret = ub320i_crypto_session_init(session, 0x1738, 0x5211);
	if (ret != -ENODEV || session->initialized) {
		ret = -EINVAL;
		goto out_error;
	}
	ret = 0;

	/*
	 * End-to-end synthetic session-input vector: AP key + session key +
	 * device-information block -> mixed seed -> mode-0 packet AES context.
	 */
	ret = ub320i_crypto_init_type11_packet_aes(
		ap_key, pc_key, device_key, packet_aes, high);
	if (ret)
		goto out_error;
	if (memcmp(high, expected_high, sizeof(expected_high))) {
		ret = -EINVAL;
		goto out_error;
	}

	for (i = 0; i < UB320I_STREAM_RECORD_SIZE; i++)
		test_record[i] = (u8)i;
	ret = ub320i_stream_transform_type11_aes(
		packet_aes, test_record, transformed_record, 1);
	memzero_explicit(packet_aes, sizeof(*packet_aes));
	if (ret)
		goto out_error;
	if (memcmp(transformed_record, expected_record,
		   sizeof(expected_record))) {
		ret = -EINVAL;
		goto out_error;
	}

	memzero_explicit(test_record, sizeof(test_record));
	memzero_explicit(transformed_record, sizeof(transformed_record));
	memzero_explicit(round10, sizeof(round10));
	memzero_explicit(ciphertext, sizeof(ciphertext));
	memzero_explicit(mixed_seed, sizeof(mixed_seed));
	memzero_explicit(high, sizeof(high));
	memzero_explicit(device_info, sizeof(device_info));
	memzero_explicit(session_ciphertext, sizeof(session_ciphertext));
	ub320i_crypto_session_destroy(session);
	kfree_sensitive(session);
	if (crypto_pipeline) {
		ub320i_crypto_pipeline_destroy(crypto_pipeline);
		kfree_sensitive(crypto_pipeline);
	}
	kfree_sensitive(pipeline_input);
	kfree_sensitive(aes);
	kfree_sensitive(packet_aes);
	pr_info("UB320-i crypto KAT: PASS (AES-128, round-10, seed, session, framer, sync and 188-byte record transform)\n");
	return 0;

out_error:
	if (aes)
		kfree_sensitive(aes);
	if (packet_aes)
		kfree_sensitive(packet_aes);
	if (crypto_pipeline) {
		ub320i_crypto_pipeline_destroy(crypto_pipeline);
		kfree_sensitive(crypto_pipeline);
	}
	kfree_sensitive(pipeline_input);
	ub320i_crypto_session_destroy(session);
	if (session)
		kfree_sensitive(session);
	memzero_explicit(device_info, sizeof(device_info));
	memzero_explicit(session_ciphertext, sizeof(session_ciphertext));
	memzero_explicit(round10, sizeof(round10));
	memzero_explicit(ciphertext, sizeof(ciphertext));
	memzero_explicit(mixed_seed, sizeof(mixed_seed));
	memzero_explicit(high, sizeof(high));
	pr_err("UB320-i crypto KAT: FAIL (%d)\n", ret);
	return ret;
}

static void __exit ub320i_crypto_kat_exit(void)
{
	pr_info("UB320-i crypto KAT: unloaded\n");
}

module_init(ub320i_crypto_kat_init);
module_exit(ub320i_crypto_kat_exit);

MODULE_AUTHOR("masterlog80 / UB320-i Linux driver research");
MODULE_DESCRIPTION("CPU-only UB320-i AES and seed derivation known-answer tests");
MODULE_LICENSE("GPL");
