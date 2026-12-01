/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "../kernel/ub320i_dvb_feed_owner.h"

struct mock_stream {
        unsigned int starts, stops;
        int start_result, stop_result;
};

static int mock_start(void *context)
{
        struct mock_stream *m = context;
        m->starts++;
        return m->start_result;
}

static int mock_stop(void *context)
{
        struct mock_stream *m = context;
        m->stops++;
        return m->stop_result;
}

static const struct ub320i_dvb_feed_owner_ops mock_ops = {
        .start_stream = mock_start,
        .stop_stream = mock_stop,
};

static void test_first_last(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { 0 };
        int a, b;

        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, &m) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &a, 100) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &b, 101) == 0);
        assert(m.starts == 1 && o.manager.active_count == 2);
        assert(o.pid_set.count == 2);
        assert(ub320i_dvb_feed_owner_stop(&o, &a) == 0 && m.stops == 0);
        assert(ub320i_dvb_feed_owner_stop(&o, &b) == 0 && m.stops == 1);
        assert(o.pid_set.count == 0 && !o.manager.stream_started);
}

static void test_failed_start_rolls_back_pid(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { .start_result = -EIO };
        int feed;

        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, &m) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &feed, 0x123) == -EIO);
        assert(o.pid_set.count == 0);
        assert(o.manager.active_count == 0);
        assert(!o.manager.stream_started);
}

static void test_duplicate_pid_snapshot_and_remove(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { 0 };
        ub320i_pid_set_u16 pids[UB320I_PID_FILTER_SET_CAPACITY] = { 0 };
        unsigned int count = 0;
        ub320i_pid_set_u32 generation = 0;
        int a, b, c;

        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, &m) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &a, 0x0100) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &b, 0x0100) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &c, 0x1fff) == 0);
        assert(ub320i_dvb_feed_owner_snapshot_pids(
                       &o, pids, UB320I_PID_FILTER_SET_CAPACITY,
                       &count, &generation) == 0);
        assert(count == 2 && pids[0] == 0x0100 && pids[1] == 0x1fff);
        assert(generation == 3);

        assert(ub320i_dvb_feed_owner_stop(&o, &b) == 0);
        assert(ub320i_dvb_feed_owner_snapshot_pids(
                       &o, pids, UB320I_PID_FILTER_SET_CAPACITY,
                       &count, &generation) == 0);
        assert(count == 2 && pids[0] == 0x0100 && pids[1] == 0x1fff);
        assert(generation == 4);

        assert(ub320i_dvb_feed_owner_stop(&o, &a) == 0);
        assert(ub320i_dvb_feed_owner_snapshot_pids(
                       &o, pids, UB320I_PID_FILTER_SET_CAPACITY,
                       &count, &generation) == 0);
        assert(count == 1 && pids[0] == 0x1fff && generation == 5);

        assert(ub320i_dvb_feed_owner_stop(&o, &c) == 0);
        assert(ub320i_dvb_feed_owner_snapshot_pids(
                       &o, pids, UB320I_PID_FILTER_SET_CAPACITY,
                       &count, &generation) == 0);
        assert(count == 0 && generation == 6);
}

static void test_pid_zero_and_invalid_pid(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { 0 };
        ub320i_pid_set_u16 pids[2] = { 0xffff, 0xffff };
        unsigned int count = 99;
        int a, b;

        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, &m) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &a, 0) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &b, 0x2000) == -EINVAL);
        assert(o.pid_set.count == 1 && o.manager.active_count == 1);
        assert(ub320i_dvb_feed_owner_snapshot_pids(
                       &o, pids, 2, &count, NULL) == 0);
        assert(count == 1 && pids[0] == 0);
        assert(ub320i_dvb_feed_owner_stop(&o, &a) == 0);
}

static void test_failed_stop_retry_and_pid_detach(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { 0 };
        int feed;

        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, &m) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &feed, 0x100) == 0);
        m.stop_result = -ETIMEDOUT;
        assert(ub320i_dvb_feed_owner_stop(&o, &feed) == -ETIMEDOUT);
        assert(o.manager.active_count == 0 && o.manager.active[0] == NULL);
        assert(o.pid_set.count == 0 && o.manager.stream_started);
        m.stop_result = 0;
        assert(ub320i_dvb_feed_owner_retry_stop(&o) == 0);
        assert(!o.manager.stream_started && m.stops == 2);
}

static void test_pending_stream_reuse(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { 0 };
        int a, b;

        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, &m) == 0);
        assert(ub320i_dvb_feed_owner_start(&o, &a, 0x100) == 0);
        m.stop_result = -EIO;
        assert(ub320i_dvb_feed_owner_stop(&o, &a) == -EIO);
        assert(ub320i_dvb_feed_owner_start(&o, &b, 0x101) == 0);
        assert(m.starts == 1 && o.manager.active_count == 1);
        assert(o.pid_set.count == 1);
        assert(ub320i_dvb_feed_owner_stop(&o, &b) == -EIO);
        m.stop_result = 0;
        assert(ub320i_dvb_feed_owner_retry_stop(&o) == 0 && m.stops == 3);
}

static void test_invalid(void)
{
        struct ub320i_dvb_feed_owner o;
        struct mock_stream m = { 0 };
        int feed;

        assert(ub320i_dvb_feed_owner_init(NULL, &mock_ops, &m) == -EINVAL);
        assert(ub320i_dvb_feed_owner_init(&o, NULL, &m) == -EINVAL);
        assert(ub320i_dvb_feed_owner_init(&o, &mock_ops, NULL) == 0);
        assert(ub320i_dvb_feed_owner_start(NULL, &feed, 0) == -EINVAL);
        assert(ub320i_dvb_feed_owner_stop(NULL, &feed) == -EINVAL);
        assert(ub320i_dvb_feed_owner_retry_stop(NULL) == -EINVAL);
        assert(ub320i_dvb_feed_owner_snapshot_pids(
                       NULL, NULL, 0, NULL, NULL) == -EINVAL);
}

int main(void)
{
        test_first_last();
        test_failed_start_rolls_back_pid();
        test_duplicate_pid_snapshot_and_remove();
        test_pid_zero_and_invalid_pid();
        test_failed_stop_retry_and_pid_detach();
        test_pending_stream_reuse();
        test_invalid();
        puts("ub320i DVB feed owner PID integration tests: PASS");
        return 0;
}
