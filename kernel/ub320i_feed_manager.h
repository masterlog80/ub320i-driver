/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_FEED_MANAGER_H
#define UB320I_FEED_MANAGER_H

/*
 * Portable first-feed/last-feed lifecycle manager.
 *
 * The manager stores caller-owned feed identities and invokes start only on
 * the transition 0 -> 1 and stop only on 1 -> 0. A failed start leaves the
 * feed set unchanged. A failed final stop is different: the feed identity is
 * removed because DVB teardown may free it even when stop_feed reports an
 * error. stream_started remains set, allowing retry_stop() or a later final
 * stop to retry the device-side stop without retaining a stale feed pointer.
 * If a new feed arrives while stop is pending, it adopts the still-running
 * stream without issuing a duplicate start. The owner must serialize all
 * operations.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <string.h>
#include <stdbool.h>
#endif

#define UB320I_FEED_MANAGER_CAPACITY 32u

struct ub320i_feed_manager_ops {
        int (*start)(void *context);
        int (*stop)(void *context);
};

struct ub320i_feed_manager {
        const struct ub320i_feed_manager_ops *ops;
        void *context;
        void *active[UB320I_FEED_MANAGER_CAPACITY];
        unsigned int active_count;
        bool stream_started;
};

static inline int
ub320i_feed_manager_init(struct ub320i_feed_manager *manager,
                         const struct ub320i_feed_manager_ops *ops,
                         void *context)
{
        if (!manager || !ops || !ops->start || !ops->stop)
                return -EINVAL;

        memset(manager, 0, sizeof(*manager));
        manager->ops = ops;
        manager->context = context;
        return 0;
}

static inline int
ub320i_feed_manager_start(struct ub320i_feed_manager *manager, void *feed)
{
        unsigned int i, free_slot = UB320I_FEED_MANAGER_CAPACITY;
        int ret;

        if (!manager || !manager->ops || !feed)
                return -EINVAL;

        for (i = 0; i < UB320I_FEED_MANAGER_CAPACITY; i++) {
                if (manager->active[i] == feed)
                        return -EALREADY;
                if (!manager->active[i] &&
                    free_slot == UB320I_FEED_MANAGER_CAPACITY)
                        free_slot = i;
        }
        if (free_slot == UB320I_FEED_MANAGER_CAPACITY)
                return -ENOSPC;

        if (!manager->stream_started) {
                ret = manager->ops->start(manager->context);
                if (ret)
                        return ret;
                manager->stream_started = true;
        }

        manager->active[free_slot] = feed;
        manager->active_count++;
        return 0;
}

static inline int
ub320i_feed_manager_retry_stop(struct ub320i_feed_manager *manager);

static inline int
ub320i_feed_manager_stop(struct ub320i_feed_manager *manager, void *feed)
{
        unsigned int i;

        if (!manager || !manager->ops || !feed)
                return -EINVAL;

        for (i = 0; i < UB320I_FEED_MANAGER_CAPACITY; i++) {
                if (manager->active[i] == feed)
                        break;
        }
        if (i == UB320I_FEED_MANAGER_CAPACITY)
                return -ENOENT;

        manager->active[i] = NULL;
        manager->active_count--;

        if (!manager->active_count)
                return ub320i_feed_manager_retry_stop(manager);

        return 0;
}

/*
 * Retry a device-side stop after the last DVB feed has already been detached.
 * Safe to call from owner-controlled recovery/disconnect work. It deliberately
 * refuses to stop while feeds remain active.
 */
static inline int
ub320i_feed_manager_retry_stop(struct ub320i_feed_manager *manager)
{
        int ret;

        if (!manager || !manager->ops)
                return -EINVAL;
        if (manager->active_count)
                return -EBUSY;
        if (!manager->stream_started)
                return 0;

        ret = manager->ops->stop(manager->context);
        if (ret)
                return ret;

        manager->stream_started = false;
        return 0;
}

#endif /* UB320I_FEED_MANAGER_H */
