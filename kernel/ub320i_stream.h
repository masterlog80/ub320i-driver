/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_STREAM_H
#define UB320I_STREAM_H

/*
 * Host-testable implementation of the captured type-0x11 188-byte device record
 * transform. The callback boundary keeps the byte-layout tests independent
 * of an AES library. Kernel builds also expose a wrapper around aes_encrypt().
 *
 * Source and destination must either be the same buffer (in-place operation)
 * or non-overlapping buffers. Record data is not retained between calls.
 */
#ifdef __KERNEL__
#include <crypto/aes.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_stream_u8;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_stream_u8;
#endif

#define UB320I_STREAM_RECORD_SIZE          188u
#define UB320I_STREAM_RECORD_HEADER_SIZE      7u
#define UB320I_STREAM_AES_BLOCK_SIZE        16u
#define UB320I_STREAM_AES_BLOCK_STRIDE      15u
#define UB320I_STREAM_AES_BLOCK_COUNT       12u
#define UB320I_STREAM_XOR_FIRST_BYTE        4u /* header bytes 1..3 stay plain */

typedef int (*ub320i_stream_encrypt_block_fn)(
		void *context,
		const ub320i_stream_u8 input[UB320I_STREAM_AES_BLOCK_SIZE],
		ub320i_stream_u8 output[UB320I_STREAM_AES_BLOCK_SIZE]);

/*
 * Transform a sequence of 188-byte device records:
 *
 * - Copy bytes 0..6 unchanged.
 * - Encrypt twelve 16-byte blocks at offsets 7 + 15*i.
 * - For i > 0, prepend the previous output block's final byte, then append
 *   the next 15 source bytes. This is the one-byte overlap/chaining observed
 *   in the vendor's type-0x11 stream routine.
 *
 * For one record, the final block starts at offset 172 and ends at byte 187.
 * The function supports exact in-place transformation or separate buffers.
 */
static inline int
ub320i_stream_transform_type11_records(
		const ub320i_stream_u8 *source,
		ub320i_stream_u8 *destination,
		size_t record_count,
		ub320i_stream_encrypt_block_fn encrypt_block,
		void *encrypt_context)
{
	ub320i_stream_u8 input_block[UB320I_STREAM_AES_BLOCK_SIZE];
	ub320i_stream_u8 output_block[UB320I_STREAM_AES_BLOCK_SIZE];
	size_t record_index;

	if (!record_count)
		return 0;
	if (!source || !destination || !encrypt_block)
		return -EINVAL;
	if (record_count > (size_t)-1 / UB320I_STREAM_RECORD_SIZE)
		return -EOVERFLOW;

	for (record_index = 0; record_index < record_count; record_index++) {
		const ub320i_stream_u8 *source_record =
			source + record_index * UB320I_STREAM_RECORD_SIZE;
		ub320i_stream_u8 *destination_record =
			destination + record_index * UB320I_STREAM_RECORD_SIZE;
		unsigned int block_index;
		int ret;

		memmove(destination_record, source_record,
			UB320I_STREAM_RECORD_HEADER_SIZE);

		for (block_index = 0;
		     block_index < UB320I_STREAM_AES_BLOCK_COUNT;
		     block_index++) {
			const size_t offset =
				UB320I_STREAM_RECORD_HEADER_SIZE +
				block_index * UB320I_STREAM_AES_BLOCK_STRIDE;

			if (block_index == 0) {
				memcpy(input_block, source_record + offset,
				       UB320I_STREAM_AES_BLOCK_SIZE);
			} else {
				input_block[0] = destination_record[offset];
				memcpy(input_block + 1, source_record + offset + 1,
				       UB320I_STREAM_AES_BLOCK_SIZE - 1u);
			}

			ret = encrypt_block(encrypt_context, input_block,
					   output_block);
			if (ret)
				return ret;

			memcpy(destination_record + offset, output_block,
			       UB320I_STREAM_AES_BLOCK_SIZE);
		}
	}

	return 0;
}

#ifdef __KERNEL__
static inline int
ub320i_stream_aes_encrypt_block(
		void *context,
		const ub320i_stream_u8 input[UB320I_STREAM_AES_BLOCK_SIZE],
		ub320i_stream_u8 output[UB320I_STREAM_AES_BLOCK_SIZE])
{
	const struct crypto_aes_ctx *aes = context;

	if (!aes || !input || !output)
		return -EINVAL;

	aes_encrypt(aes, output, input);
	return 0;
}

/* Kernel AES-128 wrapper for the captured type-0x11 device-record transform. */
static noinline int
ub320i_stream_transform_type11_aes(
		const struct crypto_aes_ctx *aes,
		const ub320i_stream_u8 *source,
		ub320i_stream_u8 *destination,
		size_t record_count)
{
	if (!aes)
		return -EINVAL;

	return ub320i_stream_transform_type11_records(
		source, destination, record_count,
		ub320i_stream_aes_encrypt_block, (void *)aes);
}
#endif /* __KERNEL__ */

/*
 * Type-0x11 payload descrambler observed in the committed capture and on
 * hardware: bytes 4..187 of a (sync-normalized) record are XORed with a single
 * session byte. The TS header (bytes 0..3) is never scrambled, so PIDs stay
 * readable; adaptation fields and payloads are.
 */
static inline void
ub320i_stream_transform_type11_xor(ub320i_stream_u8 *record,
				   ub320i_stream_u8 key)
{
	unsigned int i;

	for (i = UB320I_STREAM_XOR_FIRST_BYTE; i < UB320I_STREAM_RECORD_SIZE; i++)
		record[i] ^= key;
}

#endif /* UB320I_STREAM_H */
