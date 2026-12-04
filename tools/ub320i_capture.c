/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ub320i_capture: record a playable one-seg transport stream.
 *
 * The chip sends no PAT. This tool tunes one channel, reads the one-seg PMT
 * (fixed PID 0x1fc8), opens a demux filter for every PID the PMT names plus
 * its PCR PID, and writes a TS with a synthesized PAT inserted periodically,
 * which ffmpeg/VLC/mpv can open directly.
 *
 * Live:    ub320i_capture <channel 13-68> [seconds=60] [out.ts] [adapter=0]
 * Replay:  ub320i_capture --replay in.ts [out.ts]
 *          (feeds an already-descrambled TS through the same logic; used by
 *           the offline regression test)
 *
 * Build: cc -O2 -Wall -Wextra -o ub320i_capture tools/ub320i_capture.c
 * Live mode only reads: standard DVB tune and demux-filter ioctls.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ub320i_ts_util.h"

#if defined(__has_include)
#if __has_include(<linux/dvb/dmx.h>) && __has_include(<linux/dvb/frontend.h>)
#define UB320I_HAVE_DVB 1
#endif
#endif

#ifdef UB320I_HAVE_DVB
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/dvb/dmx.h>
#include <linux/dvb/frontend.h>
#endif

struct sink {
	FILE *fp;
	unsigned long long pid_count[8192];
};

static void sink_write(void *ctx, const uint8_t *pkt)
{
	struct sink *s = ctx;

	if (fwrite(pkt, 1, UB320I_TS_SIZE, s->fp) != UB320I_TS_SIZE) {
		perror("write");
		exit(1);
	}
	s->pid_count[ub320i_ts_pid(pkt)]++;
}

static void print_summary(const struct ub320i_recorder *r, const struct sink *s)
{
	unsigned int i, pid;

	printf("\n== summary ==\n");
	if (!r->have_pmt) {
		printf("no valid PMT seen: nothing recorded\n");
		return;
	}
	printf("program 0x%04x, PCR PID 0x%04x\n", r->pmt.program, r->pmt.pcr_pid);
	for (i = 0; i < r->pmt.es_count; i++)
		printf("  ES PID 0x%04x stream_type 0x%02x: %llu packets\n",
		       r->pmt.es_pid[i], r->pmt.es_type[i],
		       s->pid_count[r->pmt.es_pid[i]]);
	pid = r->pmt.pcr_pid;
	printf("  PCR PID 0x%04x: %llu packets\n", pid, s->pid_count[pid]);
	printf("  PMT 0x%04x: %llu packets, synthesized PAT: %llu\n",
	       UB320I_ONESEG_PMT_PID, s->pid_count[UB320I_ONESEG_PMT_PID],
	       r->pat_out);
	printf("total written: %llu packets (%llu bytes), dropped: %llu\n",
	       r->packets_out + r->pat_out,
	       (r->packets_out + r->pat_out) * UB320I_TS_SIZE, r->dropped);
}

static int replay(const char *in, const char *out)
{
	struct sink s = { 0 };
	struct ub320i_recorder r = { 0 };
	FILE *fi = fopen(in, "rb");
	uint8_t pkt[UB320I_TS_SIZE];

	if (!fi) {
		perror(in);
		return 1;
	}
	s.fp = fopen(out, "wb");
	if (!s.fp) {
		perror(out);
		return 1;
	}
	r.write = sink_write;
	r.write_ctx = &s;
	while (fread(pkt, 1, sizeof(pkt), fi) == sizeof(pkt))
		ub320i_recorder_feed(&r, pkt);
	fclose(fi);
	fclose(s.fp);
	print_summary(&r, &s);
	return r.have_pmt ? 0 : 3;
}

#ifdef UB320I_HAVE_DVB
#define MAX_FILTERS 20

struct live {
	unsigned int adapter;
	int dmx[MAX_FILTERS];
	unsigned int dmx_pid[MAX_FILTERS];
	unsigned int ndmx;
};

static double now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int open_filter(struct live *l, unsigned int pid)
{
	struct dmx_pes_filter_params f;
	char path[64];
	unsigned int i;
	int fd;

	for (i = 0; i < l->ndmx; i++)
		if (l->dmx_pid[i] == pid)
			return 0;
	if (l->ndmx >= MAX_FILTERS)
		return -1;
	snprintf(path, sizeof(path), "/dev/dvb/adapter%u/demux0", l->adapter);
	fd = open(path, O_RDWR);
	if (fd < 0) {
		perror(path);
		return -1;
	}
	ioctl(fd, DMX_SET_BUFFER_SIZE, 1u << 20);
	memset(&f, 0, sizeof(f));
	f.pid = (uint16_t)pid;
	f.input = DMX_IN_FRONTEND;
	f.output = DMX_OUT_TS_TAP;
	f.pes_type = DMX_PES_OTHER;
	f.flags = DMX_IMMEDIATE_START;
	if (ioctl(fd, DMX_SET_PES_FILTER, &f) < 0) {
		perror("DMX_SET_PES_FILTER");
		close(fd);
		return -1;
	}
	l->dmx[l->ndmx] = fd;
	l->dmx_pid[l->ndmx++] = pid;
	return 0;
}

static void on_pmt(void *ctx, const struct ub320i_pmt_info *pmt)
{
	struct live *l = ctx;
	unsigned int i;

	printf("PMT: program 0x%04x, PCR PID 0x%04x, %u elementary streams\n",
	       pmt->program, pmt->pcr_pid, pmt->es_count);
	if (pmt->pcr_pid != UB320I_ONESEG_PMT_PID && pmt->pcr_pid < 0x1fffu)
		open_filter(l, pmt->pcr_pid);
	for (i = 0; i < pmt->es_count; i++) {
		printf("  ES PID 0x%04x stream_type 0x%02x\n", pmt->es_pid[i],
		       pmt->es_type[i]);
		open_filter(l, pmt->es_pid[i]);
	}
}

static int tune_and_lock(int fe, unsigned int channel)
{
	const uint32_t hz = 473142857u + 6000000u * (channel - 13u);
	struct dtv_property props[] = {
		{ .cmd = DTV_CLEAR },
		{ .cmd = DTV_DELIVERY_SYSTEM, .u.data = SYS_ISDBT },
		{ .cmd = DTV_FREQUENCY, .u.data = hz },
		{ .cmd = DTV_BANDWIDTH_HZ, .u.data = 6000000u },
		{ .cmd = DTV_INVERSION, .u.data = INVERSION_AUTO },
		{ .cmd = DTV_TUNE },
	};
	struct dtv_properties list = { .num = sizeof(props) / sizeof(props[0]),
				       .props = props };
	double end = now_ms() + 5000;
	fe_status_t st = 0;

	if (ioctl(fe, FE_SET_PROPERTY, &list) < 0) {
		perror("FE_SET_PROPERTY");
		return -1;
	}
	printf("tuned channel %u (%u Hz)\n", channel, hz);
	while (now_ms() < end) {
		if (ioctl(fe, FE_READ_STATUS, &st) == 0 && (st & FE_HAS_LOCK)) {
			printf("frontend lock: status=0x%02x\n", st);
			return 0;
		}
		usleep(100 * 1000);
	}
	fprintf(stderr, "no lock (status=0x%02x)\n", st);
	return -1;
}

static int live_capture(unsigned int channel, unsigned int seconds,
			const char *out, unsigned int adapter)
{
	struct live l = { .adapter = adapter };
	struct sink s = { 0 };
	struct ub320i_recorder r = { 0 };
	uint8_t buf[1u << 16], carry[UB320I_TS_SIZE];
	size_t carry_len = 0;
	char path[64];
	int fe, dvr;
	unsigned int i;
	double t_end;

	snprintf(path, sizeof(path), "/dev/dvb/adapter%u/frontend0", adapter);
	fe = open(path, O_RDWR);
	if (fe < 0) {
		perror(path);
		return 1;
	}
	if (tune_and_lock(fe, channel) < 0)
		return 1;

	s.fp = fopen(out, "wb");
	if (!s.fp) {
		perror(out);
		return 1;
	}
	r.write = sink_write;
	r.write_ctx = &s;
	r.on_pmt = on_pmt;
	r.on_pmt_ctx = &l;

	snprintf(path, sizeof(path), "/dev/dvb/adapter%u/dvr0", adapter);
	dvr = open(path, O_RDONLY | O_NONBLOCK);
	if (dvr < 0) {
		perror(path);
		return 1;
	}
	if (open_filter(&l, UB320I_ONESEG_PMT_PID) < 0)
		return 1;
	printf("waiting for the PMT on PID 0x%04x, recording for %u s -> %s\n",
	       UB320I_ONESEG_PMT_PID, seconds, out);

	t_end = now_ms() + seconds * 1000.0;
	while (now_ms() < t_end) {
		struct pollfd pfd = { .fd = dvr, .events = POLLIN };
		ssize_t n;
		size_t pos = 0;

		if (poll(&pfd, 1, 100) <= 0 || !(pfd.revents & POLLIN))
			continue;
		n = read(dvr, buf, sizeof(buf));
		if (n <= 0)
			continue;
		if (carry_len) {
			size_t take = UB320I_TS_SIZE - carry_len;

			if ((size_t)n < take)
				take = (size_t)n;
			memcpy(carry + carry_len, buf, take);
			carry_len += take;
			pos = take;
			if (carry_len == UB320I_TS_SIZE) {
				ub320i_recorder_feed(&r, carry);
				carry_len = 0;
			}
		}
		while (pos + UB320I_TS_SIZE <= (size_t)n) {
			ub320i_recorder_feed(&r, buf + pos);
			pos += UB320I_TS_SIZE;
		}
		if (pos < (size_t)n) {
			memcpy(carry, buf + pos, (size_t)n - pos);
			carry_len = (size_t)n - pos;
		}
	}
	for (i = 0; i < l.ndmx; i++) {
		ioctl(l.dmx[i], DMX_STOP);
		close(l.dmx[i]);
	}
	close(dvr);
	close(fe);
	fclose(s.fp);
	print_summary(&r, &s);
	return r.have_pmt ? 0 : 3;
}
#endif /* UB320I_HAVE_DVB */

int main(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[1], "--replay"))
		return replay(argv[2], argc > 3 ? argv[3] : "oneseg.ts");
#ifdef UB320I_HAVE_DVB
	if (argc >= 2 && argv[1][0] != '-') {
		unsigned int channel = (unsigned int)strtoul(argv[1], NULL, 10);
		unsigned int seconds = argc > 2 ? (unsigned int)strtoul(argv[2], NULL, 10) : 60;
		const char *out = argc > 3 ? argv[3] : "oneseg.ts";
		unsigned int adapter = argc > 4 ? (unsigned int)strtoul(argv[4], NULL, 10) : 0;

		if (channel < 13 || channel > 68 || !seconds || seconds > 3600) {
			fprintf(stderr, "channel must be 13-68, seconds 1-3600\n");
			return 2;
		}
		return live_capture(channel, seconds, out, adapter);
	}
#endif
	fprintf(stderr,
		"usage: %s <channel 13-68> [seconds=60] [out.ts] [adapter=0]\n"
		"       %s --replay in.ts [out.ts]\n", argv[0], argv[0]);
	return 2;
}
