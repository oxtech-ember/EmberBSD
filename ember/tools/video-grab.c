/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Capture frames from a video(4) device and write one of them as a PGM image.
 * Only the brightness is kept: the tool serves camera bring-up and the view
 * of a screen or a console through a camera.
 *
 * NV12, YUY2 and UYVY frames give their luma.  A Bayer frame (BGGR or another
 * order, 8 bits) gives one point for each 2x2 cell, so the colour filter
 * does not show.  The contrast is stretched between the darkest and the
 * brightest percent of the points.
 *
 * The tool uses memory mapped streaming.  It does not use read(2).
 *
 * cc -O2 -Wall -o video-grab video-grab.c
 * video-grab [-s frames_to_skip] [device] > frame.pgm
 */

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/videoio.h>

#include <err.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NBUF	4

/* Copy frame number skip (the first is 0) into the caller's memory. */
static void
capture(int fd, uint8_t *frame, size_t size, unsigned long skip)
{
	struct v4l2_requestbuffers req = { .count = NBUF,
	    .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	struct v4l2_buffer buf;
	const uint8_t *map[NBUF];
	size_t maplen[NBUF];
	unsigned long good = 0, empty = 0;
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	uint32_t i;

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
		maplen[i] = buf.length;
		map[i] = mmap(NULL, buf.length, PROT_READ, MAP_SHARED, fd,
		    buf.m.offset);
		if (map[i] == MAP_FAILED)
			err(1, "mmap");
		if (ioctl(fd, VIDIOC_QBUF, &buf) == -1)
			err(1, "VIDIOC_QBUF");
	}
	if (ioctl(fd, VIDIOC_STREAMON, &type) == -1)
		err(1, "VIDIOC_STREAMON");

	for (;;) {
		memset(&buf, 0, sizeof(buf));
		buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory = V4L2_MEMORY_MMAP;
		if (ioctl(fd, VIDIOC_DQBUF, &buf) == -1)
			err(1, "VIDIOC_DQBUF");
		if (buf.index >= req.count)
			errx(1, "buffer index %u", buf.index);
		if (buf.bytesused < size) {
			if (++empty > 2 * skip + 100)
				errx(1, "only empty buffers");
		} else if (good++ == skip) {
			memcpy(frame, map[buf.index], size);
			break;
		}
		if (ioctl(fd, VIDIOC_QBUF, &buf) == -1)
			err(1, "VIDIOC_QBUF");
	}
	if (ioctl(fd, VIDIOC_STREAMOFF, &type) == -1)
		err(1, "VIDIOC_STREAMOFF");
	/* Older video(4) frees the buffers at close, mapped or not. */
	for (i = 0; i < req.count; i++)
		(void)munmap(__UNCONST(map[i]), maplen[i]);
}

static void
stretch(uint8_t *pic, size_t count)
{
	size_t hist[256] = { 0 };
	size_t i, sum, cut = count / 100;
	int low, high;

	for (i = 0; i < count; i++)
		hist[pic[i]]++;
	for (low = 0, sum = 0; low < 255 && sum + hist[low] <= cut; low++)
		sum += hist[low];
	for (high = 255, sum = 0; high > 0 && sum + hist[high] <= cut; high--)
		sum += hist[high];
	if (high <= low)
		return;
	for (i = 0; i < count; i++) {
		int v = (pic[i] - low) * 255 / (high - low);

		pic[i] = v < 0 ? 0 : v > 255 ? 255 : v;
	}
}

int
main(int argc, char **argv)
{
	struct v4l2_format format = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	const char *device = "/dev/video0";
	unsigned long skip = 8;
	uint32_t width, height, stride, fourcc, x, y, w, h;
	uint8_t *frame, *pic;
	size_t size;
	int ch, fd;

	while ((ch = getopt(argc, argv, "s:")) != -1) {
		switch (ch) {
		case 's':
			skip = strtoul(optarg, NULL, 10);
			break;
		default:
			fprintf(stderr,
			    "usage: video-grab [-s skip] [device]\n");
			return 2;
		}
	}
	if (optind < argc)
		device = argv[optind];

	if ((fd = open(device, O_RDONLY)) == -1)
		err(1, "%s", device);
	if (ioctl(fd, VIDIOC_G_FMT, &format) == -1)
		err(1, "VIDIOC_G_FMT");
	width = format.fmt.pix.width;
	height = format.fmt.pix.height;
	stride = format.fmt.pix.bytesperline;
	fourcc = format.fmt.pix.pixelformat;
	size = format.fmt.pix.sizeimage;
	if (width < 2 || height < 2 || size < (size_t)stride * height)
		errx(1, "unusable format %ux%u stride %u size %zu",
		    width, height, stride, size);

	if ((frame = malloc(size)) == NULL)
		err(1, NULL);
	capture(fd, frame, size, skip);
	close(fd);

	switch (fourcc) {
	case V4L2_PIX_FMT_NV12:
	case V4L2_PIX_FMT_YUYV:
	case V4L2_PIX_FMT_UYVY:
		w = width;
		h = height;
		break;
	case V4L2_PIX_FMT_SBGGR8:
		w = width / 2;
		h = height / 2;
		break;
	default:
		errx(1, "unsupported pixel format %#x", fourcc);
	}
	if ((pic = malloc((size_t)w * h)) == NULL)
		err(1, NULL);

	for (y = 0; y < h; y++) {
		const uint8_t *line = frame + (size_t)y * stride;

		for (x = 0; x < w; x++) {
			unsigned int v;

			switch (fourcc) {
			case V4L2_PIX_FMT_NV12:
				v = line[x];
				break;
			case V4L2_PIX_FMT_YUYV:
				v = line[2 * x];
				break;
			case V4L2_PIX_FMT_UYVY:
				v = line[2 * x + 1];
				break;
			default: {
				const uint8_t *a = frame +
				    (size_t)2 * y * stride + 2 * x;

				v = (a[0] + a[1] + a[stride] +
				    a[stride + 1]) / 4;
				break;
			}
			}
			pic[(size_t)y * w + x] = v;
		}
	}
	stretch(pic, (size_t)w * h);

	printf("P5\n%u %u\n255\n", w, h);
	if (fwrite(pic, w, h, stdout) != h || fflush(stdout) != 0)
		err(1, "write");
	return 0;
}
