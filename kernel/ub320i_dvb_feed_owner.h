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
typedef int (*ub320i_dvb_stream_operation_fn)(void *context);
struct ub320i_dvb_feed_owner_ops {
        ub320i_dvb_stream_operation_fn start_stream;
        ub320i_dvb_stream_operation_fn stop_stream;
};
struct ub320i_dvb_feed_owner {
        struct ub320i_feed_manager manager;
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
        if (ret)
                memset(owner, 0, sizeof(*owner));
        return ret;
}
static inline int
ub320i_dvb_feed_owner_start(struct ub320i_dvb_feed_owner *owner, void *feed)
{
        if (!owner || !owner->ops)
                return -EINVAL;
        return ub320i_feed_manager_start(&owner->manager, feed);
}
static inline int
ub320i_dvb_feed_owner_stop(struct ub320i_dvb_feed_owner *owner, void *feed)
{
        if (!owner || !owner->ops)
                return -EINVAL;
        return ub320i_feed_manager_stop(&owner->manager, feed);
}
static inline int
ub320i_dvb_feed_owner_retry_stop(struct ub320i_dvb_feed_owner *owner)
{
        if (!owner || !owner->ops)
                return -EINVAL;
        return ub320i_feed_manager_retry_stop(&owner->manager);
}
#endif
