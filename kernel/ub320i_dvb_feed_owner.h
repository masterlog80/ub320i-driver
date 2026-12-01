/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_DVB_FEED_OWNER_H
#define UB320I_DVB_FEED_OWNER_H
/*
 * Adapt DVB feed identities to one shared device stream. The first feed
 * starts it; the last feed stops it. A failed last-feed stop detaches the
 * feed pointer before attempting stop because dmxdev may free the feed even
 * when stop_filtering reports an error. Only device-side state remains.
 * The caller serializes operations (DVB core control_lock does this).
 * start_stream reports success only after the stream is active. stop_stream
 * must quiesce host URBs even on device-stop failure and be safe to retry.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <string.h>
#endif
#include "ub320i_feed_manager.h"
#include "ub320i_pid_filter_set.h"
typedef int (*ub320i_dvb_stream_operation_fn)(void *context);
struct ub320i_dvb_feed_owner_ops {
        ub320i_dvb_stream_operation_fn start_stream;
        ub320i_dvb_stream_operation_fn stop_stream;
};
struct ub320i_dvb_feed_owner {
        struct ub320i_feed_manager manager;
        struct ub320i_pid_filter_set pid_set;
        const struct ub320i_dvb_feed_owner_ops *ops;
        void *context;
};
static inline int ub320i_dvb_feed_owner_start_stream(void *context)
{
        struct ub320i_dvb_feed_owner *owner = context;
        return owner->ops->start_stream(owner->context);
}
static inline int ub320i_dvb_feed_owner_stop_stream(void *context)
{
        struct ub320i_dvb_feed_owner *owner = context;
        return owner->ops->stop_stream(owner->context);
}
static const struct ub320i_feed_manager_ops ub320i_dvb_feed_owner_manager_ops = {
        .start = ub320i_dvb_feed_owner_start_stream,
        .stop = ub320i_dvb_feed_owner_stop_stream,
};
static inline int
ub320i_dvb_feed_owner_init(struct ub320i_dvb_feed_owner *owner,
                           const struct ub320i_dvb_feed_owner_ops *ops,
                           void *context)
{
        int ret;
        if (!owner || !ops || !ops->start_stream || !ops->stop_stream)
                return -EINVAL;
        memset(owner, 0, sizeof(*owner));
        owner->ops = ops;
        owner->context = context;
        ret = ub320i_feed_manager_init(&owner->manager,
                                       &ub320i_dvb_feed_owner_manager_ops,
                                       owner);
        if (!ret)
                ret = ub320i_pid_filter_set_init(&owner->pid_set);
        if (ret)
                memset(owner, 0, sizeof(*owner));
        return ret;
}
static inline int
ub320i_dvb_feed_owner_start(struct ub320i_dvb_feed_owner *owner, void *feed,
                            ub320i_pid_set_u16 pid)
{
        int ret;

        if (!owner || !owner->ops)
                return -EINVAL;

        /* Keep software PID state atomic with first/last-feed ownership. */
        ret = ub320i_pid_filter_set_add(&owner->pid_set, feed, pid);
        if (ret)
                return ret;

        ret = ub320i_feed_manager_start(&owner->manager, feed);
        if (ret)
                (void)ub320i_pid_filter_set_remove(&owner->pid_set, feed);
        return ret;
}
static inline int
ub320i_dvb_feed_owner_stop(struct ub320i_dvb_feed_owner *owner, void *feed)
{
        unsigned int i;
        int ret;

        if (!owner || !owner->ops || !feed)
                return -EINVAL;

        /* Do not let the software PID set drift from manager feed identity. */
        for (i = 0; i < UB320I_FEED_MANAGER_CAPACITY; i++) {
                if (owner->manager.active[i] == feed)
                        break;
        }
        if (i == UB320I_FEED_MANAGER_CAPACITY)
                return -ENOENT;

        ret = ub320i_pid_filter_set_remove(&owner->pid_set, feed);
        if (ret)
                return ret;

        return ub320i_feed_manager_stop(&owner->manager, feed);
}
static inline int
ub320i_dvb_feed_owner_retry_stop(struct ub320i_dvb_feed_owner *owner)
{
        if (!owner || !owner->ops)
                return -EINVAL;
        if (owner->pid_set.count)
                return -EBUSY;
        return ub320i_feed_manager_retry_stop(&owner->manager);
}

static inline int
ub320i_dvb_feed_owner_snapshot_pids(
        const struct ub320i_dvb_feed_owner *owner,
        ub320i_pid_set_u16 *pids,
        unsigned int capacity,
        unsigned int *pid_count,
        ub320i_pid_set_u32 *generation)
{
        if (!owner || !owner->ops)
                return -EINVAL;
        return ub320i_pid_filter_set_snapshot(&owner->pid_set, pids,
                                              capacity, pid_count,
                                              generation);
}
#endif
