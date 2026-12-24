/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Hold a video(4) capture stream and print only numbers.  The tool never
 * stores or sends a picture.  It reads some bytes of each frame to count
 * frames that repeat the one before.
 *
 * cc -O2 -Wall -o video-stream video-stream.c
 * video-stream [-t seconds] [-i seconds] [device]
 */

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/videoio.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define NBUF	4
#define STALL	5000		/* ms without a frame */
#define GIVE_UP	30000		/* ms without a frame */

static volatile sig_atomic_t stop;

static void
on_signal(int sig)
{

	(void)sig;
	stop = 1;
}

static long long
now_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
		err(1, "clock_gettime");
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint32_t
sample(const volatile uint8_t *p, size_t size)
{
	uint32_t h = 2166136261u;
	size_t i;

	for (i = 0; i < size; i += 997)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

int
main(int argc, char **argv)
{
	struct v4l2_format format = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct v4l2_requestbuffers req = { .count = NBUF,
	    .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	struct v4l2_buffer buf;
	struct sigaction sa;
	const char *device = "/dev/video0", *fail = NULL;
	const uint8_t *map[NBUF];
	size_t length[NBUF], size;
	unsigned long seconds = 600, interval = 10;
	unsigned long long frames = 0, shown = 0, lost = 0, partial = 0;
	unsigned long long same = 0, order = 0, stalls = 0;
	long long start, end, report, last, stalled, t, before;
	long long gap = 0, worst = 0;
	uint32_t expected = 0, hash, previous = 0;
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	int ch, fd, n, error = 0;
	uint32_t i;

	while ((ch = getopt(argc, argv, "i:t:")) != -1) {
		switch (ch) {
		case 'i':
			interval = strtoul(optarg, NULL, 10);
			break;
		case 't':
			seconds = strtoul(optarg, NULL, 10);
			break;
		default:
			fprintf(stderr, "usage: video-stream [-t seconds] "
			    "[-i seconds] [device]\n");
			return 2;
		}
	}
	if (optind < argc)
		device = argv[optind];
	if (seconds == 0 || interval == 0)
		errx(2, "time and interval must be above zero");

	setvbuf(stdout, NULL, _IOLBF, 0);
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if ((fd = open(device, O_RDONLY)) == -1)
		err(1, "%s", device);
	if (ioctl(fd, VIDIOC_G_FMT, &format) == -1)
		err(1, "VIDIOC_G_FMT");
	size = format.fmt.pix.sizeimage;
	if (size == 0)
		errx(1, "no frame size");
	if (ioctl(fd, VIDIOC_REQBUFS, &req) == -1)
		err(1, "VIDIOC_REQBUFS");
	if (req.count > NBUF)
		req.count = NBUF;
	for (i = 0; i < req.count; i++) {
		memset(&buf, 0, sizeof(buf));
		buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory = V4L2_MEMORY_MMAP;
		buf.index = i;
		if (ioctl(fd, VIDIOC_QUERYBUF, &buf) == -1)
			err(1, "VIDIOC_QUERYBUF");
		if (buf.length < size)
			errx(1, "buffer of %u bytes for %zu", buf.length, size);
		length[i] = buf.length;
		map[i] = mmap(NULL, buf.length, PROT_READ, MAP_SHARED, fd,
		    buf.m.offset);
		if (map[i] == MAP_FAILED)
			err(1, "mmap");
		if (ioctl(fd, VIDIOC_QBUF, &buf) == -1)
			err(1, "VIDIOC_QBUF");
	}
	if (ioctl(fd, VIDIOC_STREAMON, &type) == -1)
		err(1, "VIDIOC_STREAMON");

	printf("start %ux%u, frame %zu bytes, %u buffers, %lu s\n",
	    format.fmt.pix.width, format.fmt.pix.height, size, req.count,
	    seconds);
	start = last = stalled = now_ms();
	end = start + (long long)seconds * 1000;
	report = start + (long long)interval * 1000;

	while (!stop && fail == NULL && (t = now_ms()) < end) {
		struct pollfd p = { .fd = fd, .events = POLLIN };

		n = poll(&p, 1, 200);
		if (n == -1 && errno != EINTR) {
			error = errno;
			fail = "poll";
		} else if (n > 0 && (p.revents & POLLIN) == 0) {
			fail = "poll events";
		} else if (n > 0) {
			memset(&buf, 0, sizeof(buf));
			buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
			buf.memory = V4L2_MEMORY_MMAP;
			if (ioctl(fd, VIDIOC_DQBUF, &buf) == -1) {
				error = errno;
				fail = "VIDIOC_DQBUF";
				break;
			}
			if (buf.index >= req.count) {
				fail = "buffer index";
				break;
			}
			t = now_ms();
			if (frames != 0 && t - last > gap)
				gap = t - last;
			last = stalled = t;
			if (buf.sequence - expected < 0x80000000u)
				lost += buf.sequence - expected;
			else
				order++;
			expected = buf.sequence + 1;
			if (buf.bytesused < size) {
				partial++;
			} else {
				hash = sample(map[buf.index], size);
				if (frames != 0 && hash == previous)
					same++;
				previous = hash;
			}
			frames++;
			if (ioctl(fd, VIDIOC_QBUF, &buf) == -1) {
				error = errno;
				fail = "VIDIOC_QBUF";
			}
		}

		t = now_ms();
		if (t - stalled >= STALL) {
			stalls++;
			stalled = t;
			printf("t=%lld STALL: no frame for %lld ms\n",
			    (t - start) / 1000, t - last);
			if (t - last >= GIVE_UP)
				fail = "no frames";
		}
		if (t >= report) {
			if (gap > worst)
				worst = gap;
			printf("t=%lld frames=%llu (+%llu) lost=%llu "
			    "short=%llu same=%llu order=%llu stalls=%llu "
			    "maxgap_ms=%lld\n", (t - start) / 1000, frames,
			    frames - shown, lost, partial, same, order, stalls,
			    gap);
			shown = frames;
			gap = 0;
			report += (long long)interval * 1000;
		}
	}
	if (gap > worst)
		worst = gap;
	t = now_ms() - start;

	if (fail != NULL)
		printf("ERROR: %s: %s\n", fail,
		    error != 0 ? strerror(error) : "stopped");
	printf("total: %lld s, frames=%llu fps=%.2f lost=%llu short=%llu "
	    "same=%llu order=%llu stalls=%llu maxgap_ms=%lld\n", t / 1000,
	    frames, t > 0 ? frames * 1000.0 / t : 0.0, lost, partial, same,
	    order, stalls, worst);

	printf("STREAMOFF...\n");
	before = now_ms();
	if (ioctl(fd, VIDIOC_STREAMOFF, &type) == -1) {
		warn("VIDIOC_STREAMOFF");
		fail = "VIDIOC_STREAMOFF";
	}
	printf("STREAMOFF %lld ms\n", now_ms() - before);
	for (i = 0; i < req.count; i++)
		if (munmap((void *)(uintptr_t)map[i], length[i]) == -1)
			warn("munmap");
	before = now_ms();
	if (close(fd) == -1) {
		warn("close");
		fail = "close";
	}
	printf("close %lld ms\n", now_ms() - before);

	n = fail == NULL && frames != 0 && stalls == 0 && partial == 0 &&
	    order == 0;
	printf("RESULT: %s%s\n", n ? "OK" : "FAIL",
	    stop ? " (stopped by a signal)" : "");
	return n ? 0 : 1;
}
