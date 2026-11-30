/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_BULK_FRAMER_H
#define UB320I_BULK_FRAMER_H

/*
 * Incremental framing for the 188-byte records observed on UB320-i bulk IN.
 *
 * This is not an MPEG-TS parser. The captured record sync marker is 0xC7,
 * and the first seven bytes form a device-specific header that the AES
 * transform preserves. Keep framing and AES transformation as separate
 * stages until the post-decryption record format is established.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_framer_u8;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_framer_u8;
#endif

#define UB320I_BULK_RECORD_SIZE              188u
#define UB320I_BULK_RECORD_SYNC              0xc7u
#define UB320I_BULK_DUPLICATED_TAIL_SIZE      16u
#define UB320I_BULK_SYNC_CONFIRM_RECORDS       3u
#define UB320I_BULK_SYNC_LOOKAHEAD \
	((UB320I_BULK_SYNC_CONFIRM_RECORDS - 1u) * UB320I_BULK_RECORD_SIZE + 1u)
#define UB320I_BULK_FRAMER_BUFFER_SIZE        512u

typedef int (*ub320i_bulk_record_fn)(
		void *context,
		const ub320i_framer_u8 record[UB320I_BULK_RECORD_SIZE]);

struct ub320i_bulk_framer {
	ub320i_framer_u8 buffer[UB320I_BULK_FRAMER_BUFFER_SIZE];
	size_t buffered;
	ub320i_framer_u8 previous_tail[UB320I_BULK_DUPLICATED_TAIL_SIZE];
	size_t records_emitted;
	size_t duplicated_tail_blocks;
	size_t discarded_bytes;
	size_t resynchronizations;
	ub320i_framer_u8 synchronized;
	ub320i_framer_u8 previous_tail_valid;
};

static inline void
ub320i_bulk_framer_init(struct ub320i_bulk_framer *framer)
{
	if (framer)
		memset(framer, 0, sizeof(*framer));
}

static inline void
ub320i_bulk_framer_consume(struct ub320i_bulk_framer *framer, size_t count)
{
	if (!count)
		return;

	if (count >= framer->buffered) {
		framer->buffered = 0;
		return;
	}

	memmove(framer->buffer, framer->buffer + count,
		framer->buffered - count);
	framer->buffered -= count;
}

/*
 * Look for three 0xC7 markers exactly 188 bytes apart. Three aligned markers
 * make accidental synchronization inside the encrypted bytes very unlikely.
 * On failure, retain the final two record spans so a split marker sequence can
 * complete on the next USB completion.
 */
static inline int
ub320i_bulk_framer_find_sync(struct ub320i_bulk_framer *framer)
{
	size_t offset;
	size_t last = framer->buffered - UB320I_BULK_SYNC_LOOKAHEAD;

	for (offset = 0; offset <= last; offset++) {
		if (framer->buffer[offset] == UB320I_BULK_RECORD_SYNC &&
		    framer->buffer[offset + UB320I_BULK_RECORD_SIZE] ==
			    UB320I_BULK_RECORD_SYNC &&
		    framer->buffer[offset + 2u * UB320I_BULK_RECORD_SIZE] ==
			    UB320I_BULK_RECORD_SYNC) {
			if (offset) {
				ub320i_bulk_framer_consume(framer, offset);
				framer->discarded_bytes += offset;
			}
			framer->synchronized = 1;
			framer->previous_tail_valid = 0;
			return 1;
		}
	}

	if (framer->buffered > UB320I_BULK_SYNC_LOOKAHEAD - 1u) {
		size_t discard = framer->buffered -
			(UB320I_BULK_SYNC_LOOKAHEAD - 1u);

		ub320i_bulk_framer_consume(framer, discard);
		framer->discarded_bytes += discard;
	}
	return 0;
}

/*
 * Drain all complete records currently buffered. A single duplicated 16-byte
 * copy of the preceding record's final 16 bytes is accepted only when it is
 * immediately followed by the next 0xC7 record marker. This exact pattern was
 * observed once in the supplied USBPcap capture; other alignment failures
 * return to marker-based resynchronization rather than guessing a skip length.
 */
static inline int
ub320i_bulk_framer_drain(struct ub320i_bulk_framer *framer,
			 ub320i_bulk_record_fn emit_record,
			 void *emit_context)
{
	if (!framer || !emit_record)
		return -EINVAL;

	for (;;) {
		int ret;

		if (!framer->synchronized) {
			if (framer->buffered < UB320I_BULK_SYNC_LOOKAHEAD)
				return 0;
			if (!ub320i_bulk_framer_find_sync(framer))
				return 0;
			continue;
		}

		if (!framer->buffered)
			return 0;

		if (framer->buffer[0] != UB320I_BULK_RECORD_SYNC) {
			size_t compare_length;

			if (!framer->previous_tail_valid) {
				framer->synchronized = 0;
				framer->resynchronizations++;
				continue;
			}

			compare_length = framer->buffered <
				UB320I_BULK_DUPLICATED_TAIL_SIZE ?
				framer->buffered :
				UB320I_BULK_DUPLICATED_TAIL_SIZE;

			if (memcmp(framer->buffer, framer->previous_tail,
				   compare_length) != 0) {
				framer->synchronized = 0;
				framer->previous_tail_valid = 0;
				framer->resynchronizations++;
				continue;
			}

			/* The duplicate may be split across USB completions. */
			if (framer->buffered <
			    UB320I_BULK_DUPLICATED_TAIL_SIZE + 1u)
				return 0;

			if (framer->buffer[UB320I_BULK_DUPLICATED_TAIL_SIZE] ==
			    UB320I_BULK_RECORD_SYNC) {
				ub320i_bulk_framer_consume(
					framer, UB320I_BULK_DUPLICATED_TAIL_SIZE);
				framer->duplicated_tail_blocks++;
				continue;
			}

			framer->synchronized = 0;
			framer->previous_tail_valid = 0;
			framer->resynchronizations++;
			continue;
		}

		if (framer->buffered < UB320I_BULK_RECORD_SIZE)
			return 0;

		ret = emit_record(emit_context, framer->buffer);
		if (ret)
			return ret;

		memcpy(framer->previous_tail,
		       framer->buffer + UB320I_BULK_RECORD_SIZE -
			       UB320I_BULK_DUPLICATED_TAIL_SIZE,
		       UB320I_BULK_DUPLICATED_TAIL_SIZE);
		framer->previous_tail_valid = 1;
		ub320i_bulk_framer_consume(framer, UB320I_BULK_RECORD_SIZE);
		framer->records_emitted++;
	}
}

/*
 * Feed an arbitrary-sized USB bulk completion. Records can cross completion
 * boundaries; incomplete bytes remain buffered until the next call.
 */
static inline int
ub320i_bulk_framer_push(struct ub320i_bulk_framer *framer,
			const ub320i_framer_u8 *data, size_t length,
			ub320i_bulk_record_fn emit_record,
			void *emit_context)
{
	int ret;

	if (!framer || (!data && length) || !emit_record)
		return -EINVAL;

	ret = ub320i_bulk_framer_drain(framer, emit_record, emit_context);
	if (ret)
		return ret;

	while (length) {
		size_t available = sizeof(framer->buffer) - framer->buffered;
		size_t copy_length;

		if (!available)
			return -ENOSPC;

		copy_length = length < available ? length : available;
		memcpy(framer->buffer + framer->buffered, data, copy_length);
		framer->buffered += copy_length;
		data += copy_length;
		length -= copy_length;

		ret = ub320i_bulk_framer_drain(framer, emit_record,
					       emit_context);
		if (ret)
			return ret;
	}

	return 0;
}

/*
 * Finish a stream and discard its incomplete tail. A final short USB transfer
 * or a device-side padding fragment must never be emitted as a full record.
 */
static inline size_t
ub320i_bulk_framer_finish(struct ub320i_bulk_framer *framer)
{
	size_t discarded;

	if (!framer)
		return 0;

	discarded = framer->buffered;
	framer->discarded_bytes += discarded;
	framer->buffered = 0;
	framer->synchronized = 0;
	framer->previous_tail_valid = 0;
	return discarded;
}

#endif /* UB320I_BULK_FRAMER_H */
