/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Capture frames from a video(4) device and write one of them as an image.
 *
 * The default output is the brightness as a PGM image.  NV12, YUY2 and UYVY
 * frames give their luma.  A Bayer frame (BGGR or another order, 8 bits)
 * gives one point for each 2x2 cell, so the colour filter does not show.  The
 * contrast is stretched between the darkest and the brightest percent of the
 * points.
 *
 * With -c the output is a colour PPM image from a YUV frame, converted as
 * full range BT.601, without a stretch.
 *
 * -m asks for a picture size.  The other options set V4L2 controls; a driver
 * can keep them after the program ends.  -a first returns the controls to
 * the defaults of the driver, which include the automatic exposure.
 *
 * The tool uses memory mapped streaming.  It does not use read(2).
 *
 * cc -O2 -Wall -o video-grab video-grab.c
 * video-grab [-abcv] [-e lines] [-g gain] [-m WxH] [-s skip] [-y target]
 *     [device] > image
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

/* The controls that the options set, in the order of their use. */
static const struct {
	uint32_t	id;
	const char	*name;
} controls[] = {
	{ V4L2_CID_AUTOGAIN, "auto exposure" },
	{ V4L2_CID_BACKLIGHT_COMPENSATION, "backlight compensation" },
	{ V4L2_CID_BRIGHTNESS, "exposure target" },
	{ V4L2_CID_EXPOSURE, "exposure" },
	{ V4L2_CID_GAIN, "gain" },
};
enum { AUTO, BACKLIGHT, TARGET, EXPOSURE, GAIN, NCONTROLS };

/* Return to the defaults.  The manual exposure has no use without them. */
static void
default_controls(int fd)
{
	struct v4l2_queryctrl query;
	struct v4l2_control c;
	int i;

	for (i = 0; i < NCONTROLS; i++) {
		if (i == EXPOSURE)
			continue;
		memset(&query, 0, sizeof(query));
		query.id = c.id = controls[i].id;
		if (ioctl(fd, VIDIOC_QUERYCTRL, &query) == -1)
			err(1, "%s", controls[i].name);
		c.value = query.default_value;
		if (ioctl(fd, VIDIOC_S_CTRL, &c) == -1)
			err(1, "%s", controls[i].name);
	}
}

/* Report the controls of the driver.  A missing one is not an error. */
static void
show_controls(int fd)
{
	struct v4l2_control c;
	int i;

	for (i = 0; i < NCONTROLS; i++) {
		c.id = controls[i].id;
		if (ioctl(fd, VIDIOC_G_CTRL, &c) == 0)
			warnx("%s %d", controls[i].name, c.value);
	}
}

/* Copy frame number skip (the first is 0) into the caller's memory. */
static void
capture(int fd, uint8_t *frame, size_t size, unsigned long skip, int verbose)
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
			/* While the sensor still runs. */
			if (verbose)
				show_controls(fd);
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

static uint8_t
clamp(int v)
{

	return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* Write one YUV frame as a colour image. */
static void
write_colour(const uint8_t *frame, uint32_t fourcc, uint32_t width,
    uint32_t height, uint32_t stride)
{
	uint8_t *out;
	uint32_t x, y;

	if ((out = malloc((size_t)width * 3)) == NULL)
		err(1, NULL);
	printf("P6\n%u %u\n255\n", width, height);
	for (y = 0; y < height; y++) {
		const uint8_t *line = frame + (size_t)y * stride;
		const uint8_t *chroma = frame +
		    (size_t)stride * (height + y / 2);

		for (x = 0; x < width; x++) {
			const uint32_t pair = x & ~1U;
			int luma, cb, cr;

			switch (fourcc) {
			case V4L2_PIX_FMT_NV12:
				luma = line[x];
				cb = chroma[pair];
				cr = chroma[pair + 1];
				break;
			case V4L2_PIX_FMT_YUYV:
				luma = line[2 * x];
				cb = line[2 * pair + 1];
				cr = line[2 * pair + 3];
				break;
			default:
				luma = line[2 * x + 1];
				cb = line[2 * pair];
				cr = line[2 * pair + 2];
				break;
			}
			cb -= 128;
			cr -= 128;
			out[3 * x] = clamp(luma + 359 * cr / 256);
			out[3 * x + 1] = clamp(luma - (88 * cb + 183 * cr) /
			    256);
			out[3 * x + 2] = clamp(luma + 454 * cb / 256);
		}
		if (fwrite(out, 3, width, stdout) != width)
			err(1, "write");
	}
	if (fflush(stdout) != 0)
		err(1, "write");
	free(out);
}

static int
number(const char *s)
{
	char *end;
	long v;

	v = strtol(s, &end, 0);
	if (*s == '\0' || *end != '\0' || v < 0 || v > 65535)
		errx(2, "bad number %s", s);
	return v;
}

static void
usage(void)
{

	fprintf(stderr, "usage: video-grab [-abcv] [-e lines] [-g gain] "
	    "[-m WxH] [-s skip]\n    [-y target] [device]\n");
	exit(2);
}

int
main(int argc, char **argv)
{
	struct v4l2_format format = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	const char *device = "/dev/video0";
	unsigned long skip = 30;	/* automatic exposure settles */
	int value[NCONTROLS] = { -1, -1, -1, -1, -1 };
	unsigned int want_w = 0, want_h = 0;
	int colour = 0, verbose = 0, reset = 0, change, i;
	struct v4l2_control control;
	uint32_t width, height, stride, fourcc, x, y, w, h;
	uint8_t *frame, *pic;
	size_t size;
	int ch, fd;

	while ((ch = getopt(argc, argv, "abce:g:m:s:vy:")) != -1) {
		switch (ch) {
		case 'a':
			reset = 1;
			break;
		case 'b':
			value[BACKLIGHT] = 1;
			break;
		case 'c':
			colour = 1;
			break;
		case 'e':
			value[AUTO] = 0;
			value[EXPOSURE] = number(optarg);
			break;
		case 'g':
			value[GAIN] = number(optarg);
			break;
		case 'm':
			if (sscanf(optarg, "%ux%u", &want_w, &want_h) != 2)
				usage();
			break;
		case 's':
			skip = strtoul(optarg, NULL, 10);
			break;
		case 'v':
			verbose = 1;
			break;
		case 'y':
			value[TARGET] = number(optarg);
			break;
		default:
			usage();
		}
	}
	if (optind < argc)
		device = argv[optind];
	change = reset || want_w != 0;
	for (i = 0; i < NCONTROLS; i++)
		change |= value[i] >= 0;

	if ((fd = open(device, change ? O_RDWR : O_RDONLY)) == -1)
		err(1, "%s", device);
	if (ioctl(fd, VIDIOC_G_FMT, &format) == -1)
		err(1, "VIDIOC_G_FMT");
	if (want_w != 0) {
		format.fmt.pix.width = want_w;
		format.fmt.pix.height = want_h;
		if (ioctl(fd, VIDIOC_S_FMT, &format) == -1)
			err(1, "VIDIOC_S_FMT");
	}
	if (reset)
		default_controls(fd);
	for (i = 0; i < NCONTROLS; i++) {
		if (value[i] < 0)
			continue;
		control.id = controls[i].id;
		control.value = value[i];
		if (ioctl(fd, VIDIOC_S_CTRL, &control) == -1)
			err(1, "%s", controls[i].name);
	}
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
	capture(fd, frame, size, skip, verbose);
	close(fd);
	if (want_w != 0 || verbose)
		warnx("frame %ux%u", width, height);

	if (colour) {
		if (fourcc != V4L2_PIX_FMT_NV12 &&
		    fourcc != V4L2_PIX_FMT_YUYV &&
		    fourcc != V4L2_PIX_FMT_UYVY)
			errx(1, "no colour for pixel format %#x", fourcc);
		if (fourcc == V4L2_PIX_FMT_NV12 ?
		    size < (size_t)stride * (height + (height + 1) / 2) :
		    stride < 2 * width)
			errx(1, "frame of %zu bytes is too small", size);
		write_colour(frame, fourcc, width, height, stride);
		return 0;
	}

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
