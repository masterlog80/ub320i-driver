/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_FEED_MANAGER_H
#define UB320I_FEED_MANAGER_H

/*
 * Portable first-feed/last-feed lifecycle manager.
 *
 * The manager stores caller-owned feed identities and invokes start only on
 * the transition 0 -> 1 and stop only on 1 -> 0. If either transition
 * callback fails, the feed set is left unchanged so the caller can retry.
 * The owner must serialize all operations.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <string.h>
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

        if (!manager->active_count) {
                ret = manager->ops->start(manager->context);
                if (ret)
                        return ret;
        }

        manager->active[free_slot] = feed;
        manager->active_count++;
        return 0;
}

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

        if (manager->active_count == 1) {
                int ret = manager->ops->stop(manager->context);

                if (ret)
                        return ret;
        }

        manager->active[i] = NULL;
        manager->active_count--;
        return 0;
}

#endif /* UB320I_FEED_MANAGER_H */
