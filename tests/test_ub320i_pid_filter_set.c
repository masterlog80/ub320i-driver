/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/ub320i_pid_filter_set.h"

static void test_unique_snapshot_and_duplicate_pids(void)
{
        struct ub320i_pid_filter_set set;
        ub320i_pid_set_u16 pids[4] = { 0xffff, 0xffff, 0xffff, 0xffff };
        unsigned int count = 99;
        ub320i_pid_set_u32 generation = 0;
        int a = 0, b = 0, c = 0;

        assert(ub320i_pid_filter_set_init(&set) == 0);
        assert(ub320i_pid_filter_set_add(&set, &a, 0x0020) == 0);
        assert(ub320i_pid_filter_set_add(&set, &b, 0x0030) == 0);
        assert(ub320i_pid_filter_set_add(&set, &c, 0x0020) == 0);
        assert(ub320i_pid_filter_set_snapshot(&set, pids, 4, &count,
                                               &generation) == 0);
        assert(count == 2 && pids[0] == 0x0020 && pids[1] == 0x0030);
        assert(generation == 3);
}

static void test_zero_and_null_pid_are_values(void)
{
        struct ub320i_pid_filter_set set;
        ub320i_pid_set_u16 pids[2] = { 0xffff, 0xffff };
        unsigned int count = 0;
        int zero_feed = 0, null_feed = 0;

        assert(ub320i_pid_filter_set_init(&set) == 0);
        assert(ub320i_pid_filter_set_add(&set, &zero_feed, 0x0000) == 0);
        assert(ub320i_pid_filter_set_add(&set, &null_feed, 0x1fff) == 0);
        assert(ub320i_pid_filter_set_snapshot(&set, pids, 2, &count,
                                               NULL) == 0);
        assert(count == 2 && pids[0] == 0x0000 && pids[1] == 0x1fff);
}

static void test_remove_and_generation(void)
{
        struct ub320i_pid_filter_set set;
        ub320i_pid_set_u16 pids[3];
        unsigned int count = 0;
        ub320i_pid_set_u32 generation = 0;
        int a = 0, b = 0, c = 0;

        assert(ub320i_pid_filter_set_init(&set) == 0);
        assert(ub320i_pid_filter_set_add(&set, &a, 11) == 0);
        assert(ub320i_pid_filter_set_add(&set, &b, 12) == 0);
        assert(ub320i_pid_filter_set_add(&set, &c, 11) == 0);
        assert(ub320i_pid_filter_set_remove(&set, &a) == 0);
        assert(ub320i_pid_filter_set_snapshot(&set, pids, 3, &count,
                                               &generation) == 0);
        assert(count == 2 && pids[0] == 12 && pids[1] == 11);
        assert(generation == 4);
        assert(ub320i_pid_filter_set_remove(&set, &a) == -ENOENT);
}

static void test_capacity_and_invalid_inputs(void)
{
        struct ub320i_pid_filter_set set;
        int feeds[UB320I_PID_FILTER_SET_CAPACITY + 1] = { 0 };
        ub320i_pid_set_u16 pids[UB320I_PID_FILTER_SET_CAPACITY];
        ub320i_pid_set_u16 before[UB320I_PID_FILTER_SET_CAPACITY];
        unsigned int count = 77;
        ub320i_pid_set_u32 generation = 88;
        unsigned int i;

        assert(ub320i_pid_filter_set_init(NULL) == -EINVAL);
        assert(ub320i_pid_filter_set_init(&set) == 0);
        assert(ub320i_pid_filter_set_add(NULL, &feeds[0], 1) == -EINVAL);
        assert(ub320i_pid_filter_set_add(&set, NULL, 1) == -EINVAL);
        assert(ub320i_pid_filter_set_add(&set, &feeds[0], 0x2001) == -EINVAL);
        assert(ub320i_pid_filter_set_add(&set, &feeds[0], 0x2000) == 0);
        assert(ub320i_pid_filter_set_remove(&set, &feeds[0]) == 0);
        for (i = 0; i < UB320I_PID_FILTER_SET_CAPACITY; i++)
                assert(ub320i_pid_filter_set_add(&set, &feeds[i], i) == 0);
        assert(ub320i_pid_filter_set_add(&set, &feeds[0], 99) == -EEXIST);
        assert(ub320i_pid_filter_set_add(&set, &feeds[32], 32) == -ENOSPC);

        memset(pids, 0xa5, sizeof(pids));
        memcpy(before, pids, sizeof(pids));
        assert(ub320i_pid_filter_set_snapshot(&set, pids, 31, &count,
                                               &generation) == -ENOSPC);
        assert(memcmp(pids, before, sizeof(pids)) == 0);
        assert(count == 77 && generation == 88);
        assert(ub320i_pid_filter_set_snapshot(&set, NULL, 32, &count,
                                               NULL) == -ENOSPC);
        assert(ub320i_pid_filter_set_remove(&set, NULL) == -EINVAL);
        assert(ub320i_pid_filter_set_remove(&set, &feeds[32]) == -ENOENT);
}

static void test_empty_snapshot(void)
{
        struct ub320i_pid_filter_set set;
        unsigned int count = 42;
        ub320i_pid_set_u32 generation = 42;

        assert(ub320i_pid_filter_set_init(&set) == 0);
        assert(ub320i_pid_filter_set_snapshot(&set, NULL, 0, &count,
                                               &generation) == 0);
        assert(count == 0 && generation == 0);
}

int main(void)
{
        test_unique_snapshot_and_duplicate_pids();
        test_zero_and_null_pid_are_values();
        test_remove_and_generation();
        test_capacity_and_invalid_inputs();
        test_empty_snapshot();
        puts("ub320i PID filter set tests: PASS");
        return 0;
}
