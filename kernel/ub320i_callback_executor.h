/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_CALLBACK_EXECUTOR_H
#define UB320I_CALLBACK_EXECUTOR_H

/*
 * Mockable executor for the callback-driven stream-recovery sequence.
 *
 * This is orchestration only. The owner injects synchronous operations; this
 * header contains no USB transport, URB, locking, or device-state access.
 * It is not called from probe, startup, or a live stream callback.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/types.h>
typedef u8 ub320i_executor_u8;
#else
#include <errno.h>
#include <stdint.h>
typedef uint8_t ub320i_executor_u8;
#endif

#define UB320I_CALLBACK_SNAPSHOT_SIZE 65u

enum ub320i_callback_executor_state {
        UB320I_CALLBACK_EXECUTOR_IDLE = 0,
        UB320I_CALLBACK_EXECUTOR_STOPPING_CHANNEL,
        UB320I_CALLBACK_EXECUTOR_RELEASING_READER,
        UB320I_CALLBACK_EXECUTOR_RESETTING_FILTER,
        UB320I_CALLBACK_EXECUTOR_RESTORING_SNAPSHOT,
        UB320I_CALLBACK_EXECUTOR_STARTING_READER,
        UB320I_CALLBACK_EXECUTOR_STARTING_CHANNEL,
        UB320I_CALLBACK_EXECUTOR_COMPLETE,
        UB320I_CALLBACK_EXECUTOR_FAILED,
};

struct ub320i_callback_executor_ops {
        int (*stop_channel)(void *context, ub320i_executor_u8 channel);
        int (*release_reader)(void *context, ub320i_executor_u8 channel);
        int (*reset_filter)(void *context, ub320i_executor_u8 channel,
                            ub320i_executor_u8 mode);
        int (*restore_snapshot)(void *context, ub320i_executor_u8 channel,
                                const ub320i_executor_u8 *snapshot,
                                ub320i_executor_u8 length);
        int (*start_reader)(void *context, ub320i_executor_u8 channel);
        int (*start_channel)(void *context, ub320i_executor_u8 channel);
        void (*clear_active_markers)(void *context,
                                     ub320i_executor_u8 channel);
};

struct ub320i_callback_executor {
        const struct ub320i_callback_executor_ops *ops;
        void *context;
        enum ub320i_callback_executor_state state;
        enum ub320i_callback_executor_state failed_stage;
        ub320i_executor_u8 channel;
        ub320i_executor_u8 reader_owned;
        ub320i_executor_u8 channel_stopped;
        int last_error;
        int cleanup_error;
};

/*
 * The caller serializes init/execute and invokes execute only after the
 * branch-decision helper requests a restart. The saved image is per-channel
 * runtime state and must be exactly 65 bytes. The caller must pass
 * snapshot_valid=1 only after a complete successful 65-byte snapshot read;
 * a failed or absent snapshot must never be restored.
 *
 * Callbacks must be synchronous. release_reader must not return until all
 * old reader work/URBs are quiescent and released. start_reader must either
 * fully prepare the reader or clean up its partial allocation before failing.
 * restore_snapshot may write in chunks; on any error this executor becomes
 * terminal FAILED because the device may contain a partially restored image.
 *
 * Conservative failure policy:
 * - Always attempt to release the host reader after request 0x07, even if
 *   request 0x07 fails, so host callbacks are quiesced before returning.
 * - Do not reset, restore, or restart if either old-resource stop step fails.
 * - Do not retry a partially failed restore or restart automatically.
 * - If request 0x06/start_channel fails, release the newly prepared reader,
 *   matching the Windows helper's cleanup-on-start-failure behavior.
 *
 * Windows normalizes this recovery failure to status 5. The Linux helper
 * preserves the original errno and records any rollback error separately.
 */
static inline int
ub320i_callback_executor_init(
        struct ub320i_callback_executor *executor,
        const struct ub320i_callback_executor_ops *ops,
        void *context,
        ub320i_executor_u8 channel,
        ub320i_executor_u8 reader_already_owned)
{
        if (!executor || !ops || channel > 1u ||
            reader_already_owned != 1u ||
            !ops->stop_channel || !ops->release_reader ||
            !ops->reset_filter || !ops->restore_snapshot ||
            !ops->start_reader || !ops->start_channel ||
            !ops->clear_active_markers)
                return -EINVAL;

        executor->ops = ops;
        executor->context = context;
        executor->state = UB320I_CALLBACK_EXECUTOR_IDLE;
        executor->failed_stage = UB320I_CALLBACK_EXECUTOR_IDLE;
        executor->channel = channel;
        executor->reader_owned = reader_already_owned;
        executor->channel_stopped = 0;
        executor->last_error = 0;
        executor->cleanup_error = 0;
        return 0;
}

static inline int
ub320i_callback_executor_fail(
        struct ub320i_callback_executor *executor,
        enum ub320i_callback_executor_state stage,
        int error)
{
        executor->failed_stage = stage;
        executor->last_error = error;
        executor->state = UB320I_CALLBACK_EXECUTOR_FAILED;
        return error;
}

static inline int
ub320i_callback_executor_run(
        struct ub320i_callback_executor *executor,
        ub320i_executor_u8 filter_mode,
        const ub320i_executor_u8 *snapshot,
        ub320i_executor_u8 snapshot_length,
        ub320i_executor_u8 snapshot_valid)
{
        int stop_error;
        int release_error;
        int ret;

        if (!executor || !executor->ops || !snapshot ||
            snapshot_length != UB320I_CALLBACK_SNAPSHOT_SIZE ||
            snapshot_valid > 1u)
                return -EINVAL;
        if (executor->state != UB320I_CALLBACK_EXECUTOR_IDLE)
                return -EBUSY;
        /*
         * The Windows snapshot-read status is ignored at its call site.
         * Refuse recovery before stopping/releasing anything unless the owner
         * can attest that all 65 bytes came from a successful read.
         */
        if (!snapshot_valid)
                return -ENODATA;
        executor->last_error = 0;
        executor->cleanup_error = 0;

        executor->state = UB320I_CALLBACK_EXECUTOR_STOPPING_CHANNEL;
        stop_error = executor->ops->stop_channel(executor->context,
                                                  executor->channel);
        if (!stop_error)
                executor->channel_stopped = 1;

        /*
         * Quiesce the host reader even when the device-side stop command
         * failed. Never continue into filter reset/restore after either error.
         */
        executor->state = UB320I_CALLBACK_EXECUTOR_RELEASING_READER;
        release_error = executor->ops->release_reader(executor->context,
                                                       executor->channel);
        if (!release_error)
                executor->reader_owned = 0;
        else
                executor->cleanup_error = release_error;

        if (stop_error)
                return ub320i_callback_executor_fail(
                        executor, UB320I_CALLBACK_EXECUTOR_STOPPING_CHANNEL,
                        stop_error);
        if (release_error)
                return ub320i_callback_executor_fail(
                        executor, UB320I_CALLBACK_EXECUTOR_RELEASING_READER,
                        release_error);

        executor->state = UB320I_CALLBACK_EXECUTOR_RESETTING_FILTER;
        ret = executor->ops->reset_filter(executor->context,
                                          executor->channel, filter_mode);
        if (ret)
                return ub320i_callback_executor_fail(
                        executor, UB320I_CALLBACK_EXECUTOR_RESETTING_FILTER,
                        ret);

        executor->state = UB320I_CALLBACK_EXECUTOR_RESTORING_SNAPSHOT;
        ret = executor->ops->restore_snapshot(
                executor->context, executor->channel, snapshot,
                UB320I_CALLBACK_SNAPSHOT_SIZE);
        if (ret)
                return ub320i_callback_executor_fail(
                        executor, UB320I_CALLBACK_EXECUTOR_RESTORING_SNAPSHOT,
                        ret);

        executor->state = UB320I_CALLBACK_EXECUTOR_STARTING_READER;
        ret = executor->ops->start_reader(executor->context,
                                          executor->channel);
        if (ret)
                return ub320i_callback_executor_fail(
                        executor, UB320I_CALLBACK_EXECUTOR_STARTING_READER,
                        ret);
        executor->reader_owned = 1;

        executor->state = UB320I_CALLBACK_EXECUTOR_STARTING_CHANNEL;
        ret = executor->ops->start_channel(executor->context,
                                           executor->channel);
        if (ret) {
                executor->cleanup_error = executor->ops->release_reader(
                        executor->context, executor->channel);
                if (!executor->cleanup_error)
                        executor->reader_owned = 0;
                return ub320i_callback_executor_fail(
                        executor, UB320I_CALLBACK_EXECUTOR_STARTING_CHANNEL,
                        ret);
        }

        executor->ops->clear_active_markers(executor->context,
                                            executor->channel);
        executor->state = UB320I_CALLBACK_EXECUTOR_COMPLETE;
        return 0;
}

#endif /* UB320I_CALLBACK_EXECUTOR_H */
