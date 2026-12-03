/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ub320i_dvr_probe: tune one ISDB-T channel, hold a demux filter on one PID
 * (default 0x1fc8, the one-seg PMT) open for N seconds, and report what
 * arrives on dvr0. The chip's output carries no PAT, so PID 0 stays empty. The driver's PID filter accepts only 0x0000-0x1fff, so the 0x2000
 * whole-TS wildcard is rejected with -EINVAL; use a specific PID.
 *
 * Why this exists: dvbv5-scan closes its feed after about a second, but a
 * captured Windows session needed ~3 s between channel start and the first
 * data. This holds the stream open long enough and reports:
 *   - when the first byte arrived (ms after the filter started) and the
 *     per-second byte counts,
 *   - TS sync alignment, transport_error/scrambling bits, a PID histogram,
 *   - an MPEG-2 CRC32 check of every single-packet PSI section: crc_ok > 0
 *     with crc_bad == 0 means the payload is decoded correctly end to end.
 *
 * Build: cc -O2 -Wall -Wextra -o ub320i_dvr_probe tools/ub320i_dvr_probe.c
 * Usage: ub320i_dvr_probe <channel 13-68> [seconds=15] [adapter=0] [pid=0x1fc8]
 *
 * It only reads: no register writes, no driver controls other than the
 * standard DVB tune and demux-filter ioctls.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <linux/dvb/dmx.h>
#include <linux/dvb/frontend.h>

#define TS_SIZE 188
#define READ_BUFFER (1u << 20)

static double now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static int tune(int fe, unsigned int channel)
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
	struct dtv_properties list = {
		.num = sizeof(props) / sizeof(props[0]),
		.props = props,
	};

	if (ioctl(fe, FE_SET_PROPERTY, &list) < 0) {
		perror("FE_SET_PROPERTY");
		return -1;
	}
	printf("tuned channel %u (%u Hz)\n", channel, hz);
	return 0;
}

static int wait_lock(int fe, int timeout_ms)
{
	double end = now_ms() + timeout_ms;
	fe_status_t status = 0;

	while (now_ms() < end) {
		if (ioctl(fe, FE_READ_STATUS, &status) == 0 &&
		    (status & FE_HAS_LOCK)) {
			printf("frontend lock: status=0x%02x\n", status);
			return 0;
		}
		usleep(100 * 1000);
	}
	printf("frontend did not report lock (status=0x%02x)\n", status);
	return -1;
}

struct stats {
	uint64_t bytes, packets, bad_sync, tei, scrambled;
	uint64_t psi_sections, psi_crc_ok, psi_crc_bad;
	uint64_t pid_count[8192];
};

static unsigned int crc32_mpeg(const uint8_t *data, unsigned int length)
{
	unsigned int crc = 0xffffffffu, i;
	int bit;

	for (i = 0; i < length; i++) {
		crc ^= (unsigned int)data[i] << 24;
		for (bit = 0; bit < 8; bit++)
			crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u
						  : (crc << 1);
	}
	return crc;
}

static void analyze(struct stats *s, const uint8_t *p)
{
	unsigned int pid, afc, off, ptr, sec;

	s->packets++;
	if (p[0] != 0x47) {
		s->bad_sync++;
		return;
	}
	pid = ((p[1] & 0x1fu) << 8) | p[2];
	s->pid_count[pid]++;
	if (p[1] & 0x80)
		s->tei++;
	if (p[3] & 0xc0)
		s->scrambled++;
	if (!(p[1] & 0x40) || !((p[3] >> 4) & 1))
		return;

	off = 4;
	afc = (p[3] >> 4) & 3;
	if (afc & 2) {
		off += 1u + p[4];
		if (off >= TS_SIZE)
			return;
	}
	sec = off + 1u + p[off];
	if (sec + 3u > TS_SIZE)
		return;
	ptr = 3u + (((unsigned int)(p[sec + 1] & 0x0fu) << 8) | p[sec + 2]);
	if (sec + ptr > TS_SIZE || ptr < 8u)
		return; /* spans packets: not examined */
	s->psi_sections++;
	if (crc32_mpeg(p + sec, ptr) == 0u)
		s->psi_crc_ok++;
	else
		s->psi_crc_bad++;
}

int main(int argc, char **argv)
{
	unsigned int channel, seconds = 15, adapter = 0, pid = 0x1fc8;
	char path[64];
	int fe, dmx, dvr;
	struct dmx_pes_filter_params filter;
	static struct stats s;
	uint8_t *buffer, carry[TS_SIZE];
	size_t carry_len = 0;
	double t_start, t_first = -1, t_end, t_sec;
	uint64_t last_bytes = 0;
	int i, shown = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: %s <channel 13-68> [seconds=15] [adapter=0] [pid=0x1fc8]\n",
			argv[0]);
		return 2;
	}
	channel = (unsigned int)strtoul(argv[1], NULL, 10);
	if (argc > 2)
		seconds = (unsigned int)strtoul(argv[2], NULL, 10);
	if (argc > 3)
		adapter = (unsigned int)strtoul(argv[3], NULL, 10);
	if (argc > 4)
		pid = (unsigned int)strtoul(argv[4], NULL, 0);
	if (channel < 13 || channel > 68 || !seconds || seconds > 600 ||
	    pid > 0x1fff) {
		fprintf(stderr,
			"channel must be 13-68, seconds 1-600, pid 0-0x1fff\n");
		return 2;
	}

	snprintf(path, sizeof(path), "/dev/dvb/adapter%u/frontend0", adapter);
	fe = open(path, O_RDWR);
	if (fe < 0) {
		perror(path);
		return 1;
	}
	if (tune(fe, channel) < 0 || wait_lock(fe, 5000) < 0)
		fprintf(stderr, "continuing without confirmed lock\n");

	snprintf(path, sizeof(path), "/dev/dvb/adapter%u/demux0", adapter);
	dmx = open(path, O_RDWR);
	if (dmx < 0) {
		perror(path);
		return 1;
	}
	ioctl(dmx, DMX_SET_BUFFER_SIZE, 4u << 20);
	memset(&filter, 0, sizeof(filter));
	filter.pid = (uint16_t)pid;
	filter.input = DMX_IN_FRONTEND;
	filter.output = DMX_OUT_TS_TAP;
	filter.pes_type = DMX_PES_OTHER;
	filter.flags = DMX_IMMEDIATE_START;

	snprintf(path, sizeof(path), "/dev/dvb/adapter%u/dvr0", adapter);
	dvr = open(path, O_RDONLY | O_NONBLOCK);
	if (dvr < 0) {
		perror(path);
		return 1;
	}

	buffer = malloc(READ_BUFFER);
	if (!buffer)
		return 1;

	t_start = now_ms();
	if (ioctl(dmx, DMX_SET_PES_FILTER, &filter) < 0) {
		perror("DMX_SET_PES_FILTER");
		return 1;
	}
	printf("filter on PID 0x%04x started; holding for %u s\n", pid, seconds);

	t_end = t_start + seconds * 1000.0;
	t_sec = t_start + 1000.0;
	while (now_ms() < t_end) {
		struct pollfd pfd = { .fd = dvr, .events = POLLIN };
		ssize_t n;
		size_t pos = 0;

		if (poll(&pfd, 1, 100) > 0 && (pfd.revents & POLLIN)) {
			n = read(dvr, buffer, READ_BUFFER);
			if (n > 0) {
				if (t_first < 0) {
					t_first = now_ms() - t_start;
					printf("first data after %.0f ms (%zd bytes)\nfirst bytes:", t_first, n);
					for (i = 0; i < 16 && i < n; i++)
						printf(" %02x", buffer[i]);
					printf("\n");
				}
				s.bytes += (uint64_t)n;
				/* Re-assemble 188-byte packets across reads. */
				if (carry_len) {
					size_t need = TS_SIZE - carry_len;
					size_t take = (size_t)n < need ? (size_t)n : need;

					memcpy(carry + carry_len, buffer, take);
					carry_len += take;
					pos = take;
					if (carry_len == TS_SIZE) {
						analyze(&s, carry);
						carry_len = 0;
					}
				}
				while (pos + TS_SIZE <= (size_t)n) {
					analyze(&s, buffer + pos);
					pos += TS_SIZE;
				}
				if (pos < (size_t)n) {
					memcpy(carry, buffer + pos, (size_t)n - pos);
					carry_len = (size_t)n - pos;
				}
			}
		}
		if (now_ms() >= t_sec) {
			printf("t=%2u s  bytes/s=%llu  total=%llu\n",
			       ++shown,
			       (unsigned long long)(s.bytes - last_bytes),
			       (unsigned long long)s.bytes);
			last_bytes = s.bytes;
			t_sec += 1000.0;
		}
	}

	ioctl(dmx, DMX_STOP);
	printf("\n== result ==\n");
	if (t_first < 0)
		printf("NO DATA in %u s\n", seconds);
	else
		printf("first data at %.0f ms\n", t_first);
	printf("bytes=%llu packets=%llu bad_sync=%llu tei=%llu scrambled_bits=%llu\n",
	       (unsigned long long)s.bytes, (unsigned long long)s.packets,
	       (unsigned long long)s.bad_sync, (unsigned long long)s.tei,
	       (unsigned long long)s.scrambled);
	printf("PSI sections (single-packet): examined=%llu crc_ok=%llu crc_bad=%llu\n",
	       (unsigned long long)s.psi_sections,
	       (unsigned long long)s.psi_crc_ok,
	       (unsigned long long)s.psi_crc_bad);
	printf("top PIDs:");
	for (i = 0; i < 6; i++) {
		unsigned int best = 0, pid;
		uint64_t bestc = 0;

		for (pid = 0; pid < 8192; pid++)
			if (s.pid_count[pid] > bestc) {
				bestc = s.pid_count[pid];
				best = pid;
			}
		if (!bestc)
			break;
		printf(" 0x%04x=%llu", best, (unsigned long long)bestc);
		s.pid_count[best] = 0;
	}
	printf("\n");
	free(buffer);
	close(dvr);
	close(dmx);
	close(fe);
	return t_first < 0 ? 3 : 0;
}
