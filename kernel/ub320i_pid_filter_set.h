/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef UB320I_PID_FILTER_SET_H
#define UB320I_PID_FILTER_SET_H

/*
 * Host-testable aggregation of DVB feed identities into unique 13-bit PIDs.
 *
 * This is deliberately only a software snapshot. It does not assign meaning
 * to an empty hardware table, unused hardware slots, wildcard values, or
 * hardware filter enable/disable state. In particular PID 0 and PID 0x1fff
 * are retained as ordinary valid 13-bit PID values; neither is a sentinel.
 * 0x2000 is the DVB demux's "all PIDs" feed (dvbv5-zap -P, full-TS recording);
 * the software demux implements it.
 *
 * The owner must serialize add/remove/snapshot operations.
 */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
typedef u8 ub320i_pid_set_u8;
typedef u16 ub320i_pid_set_u16;
typedef u32 ub320i_pid_set_u32;
#else
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t ub320i_pid_set_u8;
typedef uint16_t ub320i_pid_set_u16;
typedef uint32_t ub320i_pid_set_u32;
#endif

#define UB320I_PID_FILTER_SET_CAPACITY 32u
#define UB320I_PID_FILTER_VALUE_MAX    0x2000u /* DVB whole-TS feed */

struct ub320i_pid_filter_entry {
        const void *feed;
        ub320i_pid_set_u16 pid;
};

struct ub320i_pid_filter_set {
        struct ub320i_pid_filter_entry entries[
                UB320I_PID_FILTER_SET_CAPACITY];
        unsigned int count;
        ub320i_pid_set_u32 generation;
};

static inline int
ub320i_pid_filter_set_init(struct ub320i_pid_filter_set *set)
{
        if (!set)
                return -EINVAL;
        memset(set, 0, sizeof(*set));
        return 0;
}

static inline int
ub320i_pid_filter_set_add(struct ub320i_pid_filter_set *set,
                          const void *feed,
                          ub320i_pid_set_u16 pid)
{
        unsigned int i;

        if (!set || !feed || pid > UB320I_PID_FILTER_VALUE_MAX)
                return -EINVAL;
        for (i = 0; i < set->count; i++) {
                if (set->entries[i].feed == feed)
                        return -EEXIST;
        }
        if (set->count >= UB320I_PID_FILTER_SET_CAPACITY)
                return -ENOSPC;

        set->entries[set->count].feed = feed;
        set->entries[set->count].pid = pid;
        set->count++;
        set->generation++;
        return 0;
}

static inline int
ub320i_pid_filter_set_remove(struct ub320i_pid_filter_set *set,
                             const void *feed)
{
        unsigned int i;

        if (!set || !feed)
                return -EINVAL;
        for (i = 0; i < set->count; i++) {
                if (set->entries[i].feed != feed)
                        continue;
                for (; i + 1u < set->count; i++)
                        set->entries[i] = set->entries[i + 1u];
                set->count--;
                memset(&set->entries[set->count], 0,
                       sizeof(set->entries[set->count]));
                set->generation++;
                return 0;
        }
        return -ENOENT;
}

/*
 * Copy the unique PIDs in first-seen order. Duplicate feed identities are
 * forbidden, but multiple feeds may share one PID. On -ENOSPC/-EINVAL, neither
 * the output array nor generation output is modified.
 */
static inline int
ub320i_pid_filter_set_snapshot(const struct ub320i_pid_filter_set *set,
                               ub320i_pid_set_u16 *pids,
                               unsigned int capacity,
                               unsigned int *pid_count,
                               ub320i_pid_set_u32 *generation)
{
        ub320i_pid_set_u16 unique[UB320I_PID_FILTER_SET_CAPACITY];
        unsigned int unique_count = 0;
        unsigned int i, j;

        if (!set || !pid_count || (set->count && !set->entries[0].feed))
                return -EINVAL;

        for (i = 0; i < set->count; i++) {
                for (j = 0; j < unique_count; j++) {
                        if (unique[j] == set->entries[i].pid)
                                break;
                }
                if (j == unique_count)
                        unique[unique_count++] = set->entries[i].pid;
        }

        if (unique_count > capacity || (unique_count && !pids))
                return -ENOSPC;

        if (unique_count)
                memcpy(pids, unique, unique_count * sizeof(unique[0]));
        *pid_count = unique_count;
        if (generation)
                *generation = set->generation;
        return 0;
}

#endif /* UB320I_PID_FILTER_SET_H */
