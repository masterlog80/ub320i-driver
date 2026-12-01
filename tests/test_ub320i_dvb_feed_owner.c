/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "../kernel/ub320i_dvb_feed_owner.h"
struct mock_stream { unsigned int starts, stops; int start_result, stop_result; };
static int mock_start(void *context) { struct mock_stream *m=context; m->starts++; return m->start_result; }
static int mock_stop(void *context) { struct mock_stream *m=context; m->stops++; return m->stop_result; }
static const struct ub320i_dvb_feed_owner_ops mock_ops = {
        .start_stream=mock_start, .stop_stream=mock_stop,
};
static void test_first_last(void)
{
        struct ub320i_dvb_feed_owner o; struct mock_stream m={0}; int a,b;
        assert(ub320i_dvb_feed_owner_init(&o,&mock_ops,&m)==0);
        assert(ub320i_dvb_feed_owner_start(&o,&a)==0);
        assert(ub320i_dvb_feed_owner_start(&o,&b)==0);
        assert(m.starts==1 && o.manager.active_count==2);
        assert(ub320i_dvb_feed_owner_stop(&o,&a)==0 && m.stops==0);
        assert(ub320i_dvb_feed_owner_stop(&o,&b)==0 && m.stops==1);
        assert(!o.manager.stream_started);
}
static void test_failed_stop_retry(void)
{
        struct ub320i_dvb_feed_owner o; struct mock_stream m={0}; int f;
        assert(ub320i_dvb_feed_owner_init(&o,&mock_ops,&m)==0);
        assert(ub320i_dvb_feed_owner_start(&o,&f)==0);
        m.stop_result=-ETIMEDOUT;
        assert(ub320i_dvb_feed_owner_stop(&o,&f)==-ETIMEDOUT);
        assert(o.manager.active_count==0 && o.manager.active[0]==NULL);
        assert(o.manager.stream_started);
        m.stop_result=0;
        assert(ub320i_dvb_feed_owner_retry_stop(&o)==0);
        assert(!o.manager.stream_started && m.stops==2);
}
static void test_pending_stream_reuse(void)
{
        struct ub320i_dvb_feed_owner o; struct mock_stream m={0}; int a,b;
        assert(ub320i_dvb_feed_owner_init(&o,&mock_ops,&m)==0);
        assert(ub320i_dvb_feed_owner_start(&o,&a)==0);
        m.stop_result=-EIO;
        assert(ub320i_dvb_feed_owner_stop(&o,&a)==-EIO);
        assert(ub320i_dvb_feed_owner_start(&o,&b)==0);
        assert(m.starts==1 && o.manager.active_count==1);
        assert(ub320i_dvb_feed_owner_stop(&o,&b)==-EIO);
        m.stop_result=0;
        assert(ub320i_dvb_feed_owner_retry_stop(&o)==0 && m.stops==3);
}
static void test_invalid(void)
{
        struct ub320i_dvb_feed_owner o; struct mock_stream m={0}; int f;
        assert(ub320i_dvb_feed_owner_init(NULL,&mock_ops,&m)==-EINVAL);
        assert(ub320i_dvb_feed_owner_init(&o,NULL,&m)==-EINVAL);
        assert(ub320i_dvb_feed_owner_init(&o,&mock_ops,NULL)==0);
        assert(ub320i_dvb_feed_owner_start(NULL,&f)==-EINVAL);
        assert(ub320i_dvb_feed_owner_stop(NULL,&f)==-EINVAL);
        assert(ub320i_dvb_feed_owner_retry_stop(NULL)==-EINVAL);
}
int main(void)
{
        test_first_last(); test_failed_stop_retry(); test_pending_stream_reuse(); test_invalid();
        puts("ub320i DVB feed owner tests: PASS"); return 0;
}
