/* SPDX-License-Identifier: BSD-2-Clause */
/* Run only on the private frontend echo endpoint of an EmberBSD test kernel. */
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/poll.h>
#include <sys/videoio.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct port {
	uint8_t *p;
	struct v4l2_buffer b;
};

static struct port
port(int fd, uint32_t type)
{
	struct port p = { .b = { .type = type, .memory = V4L2_MEMORY_MMAP } };
	struct v4l2_requestbuffers r = { .type = type, .count = 2,
	    .memory = V4L2_MEMORY_MMAP };
	assert(ioctl(fd, VIDIOC_REQBUFS, &r) == 0 && r.count == 2);
	assert(ioctl(fd, VIDIOC_QUERYBUF, &p.b) == 0 && p.b.length >= 16);
	p.p = mmap(NULL, p.b.length, PROT_READ | PROT_WRITE, MAP_SHARED,
	    fd, p.b.m.offset);
	assert(p.p != MAP_FAILED);
	return p;
}

static void
check_async_failure(const char *path)
{
	uint32_t out = V4L2_BUF_TYPE_VIDEO_OUTPUT, cap = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	int fd = open(path, O_RDWR | O_NONBLOCK);
	assert(fd >= 0);
	struct port src = port(fd, out), dst = port(fd, cap);
	memset(src.p, 0x7d, src.b.length);
	assert(ioctl(fd, VIDIOC_QBUF, &src.b) == 0 && ioctl(fd, VIDIOC_QBUF, &dst.b) == 0);
	assert(ioctl(fd, VIDIOC_STREAMON, &cap) == 0 && ioctl(fd, VIDIOC_STREAMON, &out) == 0);
	struct pollfd p = { .fd = fd, .events = POLLIN };
	assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLERR) && !(p.revents & POLLIN));
	assert(ioctl(fd, VIDIOC_DQBUF, &dst.b) == -1 && errno == EIO);
	assert(ioctl(fd, VIDIOC_DQBUF, &src.b) == -1 && errno == EIO);
	assert(ioctl(fd, VIDIOC_STREAMOFF, &cap) == -1 && errno == EBUSY);
	assert(ioctl(fd, VIDIOC_STREAMOFF, &cap) == 0);
	assert(ioctl(fd, VIDIOC_STREAMOFF, &out) == 0);
	assert(close(fd) == 0);
	assert(munmap(src.p, src.b.length) == 0 && munmap(dst.p, dst.b.length) == 0);
}

static void
check_held_capture(const char *path)
{
	uint32_t out = V4L2_BUF_TYPE_VIDEO_OUTPUT, cap = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	int fd = open(path, O_RDWR | O_NONBLOCK);
	assert(fd >= 0);
	struct port src = port(fd, out), dst = port(fd, cap);
	memset(src.p, 0x7e, src.b.length);
	assert(ioctl(fd, VIDIOC_QBUF, &src.b) == 0 && ioctl(fd, VIDIOC_QBUF, &dst.b) == 0);
	assert(ioctl(fd, VIDIOC_STREAMON, &cap) == 0 && ioctl(fd, VIDIOC_STREAMON, &out) == 0);
	struct pollfd p = { .fd = fd, .events = POLLOUT };
	assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLOUT));
	assert(ioctl(fd, VIDIOC_DQBUF, &src.b) == 0);
	assert(ioctl(fd, VIDIOC_STREAMOFF, &cap) == -1 && errno == EBUSY);
	assert(ioctl(fd, VIDIOC_DQBUF, &dst.b) == -1 && errno == EBUSY);
	assert(ioctl(fd, VIDIOC_STREAMOFF, &cap) == 0);
	assert(ioctl(fd, VIDIOC_STREAMOFF, &out) == 0);
	assert(close(fd) == 0);
	assert(munmap(src.p, src.b.length) == 0 && munmap(dst.p, dst.b.length) == 0);
}

struct stream {
	int fd;
	struct port src, dst;
};

static struct stream
start_stream(const char *path)
{
	uint32_t out = V4L2_BUF_TYPE_VIDEO_OUTPUT, cap = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	struct stream s = { .fd = open(path, O_RDWR | O_NONBLOCK) };
	assert(s.fd >= 0);
	s.src = port(s.fd, out);
	s.dst = port(s.fd, cap);
	assert(ioctl(s.fd, VIDIOC_STREAMON, &cap) == 0);
	assert(ioctl(s.fd, VIDIOC_STREAMON, &out) == 0);
	return s;
}

static void
enqueue(struct stream *s, uint8_t marker, unsigned int sequence)
{
	memset(s->src.p, marker, s->src.b.length);
	s->src.b.bytesused = s->src.b.length;
	s->src.b.timestamp.tv_sec = 100 + marker;
	s->src.b.timestamp.tv_usec = 700 + sequence;
	assert(ioctl(s->fd, VIDIOC_QBUF, &s->dst.b) == 0);
	assert(ioctl(s->fd, VIDIOC_QBUF, &s->src.b) == 0);
}

static void
receive(struct stream *s, uint8_t marker, unsigned int sequence)
{
	struct pollfd p = { .fd = s->fd, .events = POLLIN };
	assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLIN) && !(p.revents & POLLERR));
	assert(ioctl(s->fd, VIDIOC_DQBUF, &s->dst.b) == 0);
	assert(ioctl(s->fd, VIDIOC_DQBUF, &s->src.b) == 0);
	assert(s->dst.b.sequence == sequence && s->src.b.sequence == sequence);
	assert(s->dst.b.timestamp.tv_sec == 100 + marker &&
	    s->dst.b.timestamp.tv_usec == (long)(700 + sequence));
	assert(s->dst.b.bytesused == 16 && (s->dst.b.flags & V4L2_BUF_FLAG_KEYFRAME) &&
	    !(s->dst.b.flags & (V4L2_BUF_FLAG_LAST | V4L2_BUF_FLAG_ERROR)));
	for (unsigned int i = 0; i < 16; i++)
		assert(s->dst.p[i] == marker);
}

static void
unmap_ports(const struct stream *s)
{
	assert(munmap(s->src.p, s->src.b.length) == 0);
	assert(munmap(s->dst.p, s->dst.b.length) == 0);
}

static void
check_peer_after_close(const char *path)
{
	struct stream a = start_stream(path), b = start_stream(path);
	enqueue(&a, 0x21, 0);
	enqueue(&b, 0x41, 0);
	receive(&a, 0x21, 0);
	receive(&b, 0x41, 0);
	assert(close(a.fd) == 0);

	enqueue(&b, 0x42, 1);
	struct stream c = start_stream(path);
	enqueue(&c, 0x61, 0);
	/* An old mapping remains live after close. A replacement open must
	 * receive a new object even when its fd number and offsets match. */
	memset(a.dst.p, 0x33, 16);
	receive(&c, 0x61, 0);
	receive(&b, 0x42, 1);
	assert(a.dst.p[0] == 0x33 && a.dst.p[15] == 0x33);
	unmap_ports(&a);

	/* The fixture holds both tickets and reports EIO for marker 0x7d.
	 * Close the failed fd without STREAMOFF while B remains streaming. */
	enqueue(&c, 0x7d, 1);
	enqueue(&b, 0x43, 2);
	struct pollfd p = { .fd = c.fd, .events = POLLIN };
	assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLERR) && !(p.revents & POLLIN));
	assert(ioctl(c.fd, VIDIOC_DQBUF, &c.dst.b) == -1 && errno == EIO);
	assert(ioctl(c.fd, VIDIOC_DQBUF, &c.src.b) == -1 && errno == EIO);
	assert(close(c.fd) == 0);
	receive(&b, 0x43, 2);
	struct stream d = start_stream(path);
	enqueue(&d, 0x62, 0);
	enqueue(&b, 0x44, 3);
	memset(c.dst.p, 0x77, 16);
	receive(&b, 0x44, 3);
	receive(&d, 0x62, 0);
	assert(c.dst.p[0] == 0x77 && c.dst.p[15] == 0x77);
	unmap_ports(&c);
	assert(close(d.fd) == 0 && close(b.fd) == 0);
	unmap_ports(&d);
	unmap_ports(&b);
	puts("Peer-close PASS: B retained sequence 0..3 and its timestamps across normal close,"
	    " fresh open, EIO/direct close and a second fresh open. Both replacements began at 0.");
}

int
main(int argc, char **argv)
{
	int fd[2], i;
	struct port raw[2], coded[2];
	struct v4l2_capability caps;
	struct v4l2_encoder_cmd stop = { .cmd = V4L2_ENC_CMD_STOP };
	uint32_t out = V4L2_BUF_TYPE_VIDEO_OUTPUT, cap = V4L2_BUF_TYPE_VIDEO_CAPTURE;

	if (argc != 2)
		return 2;
	for (i = 0; i < 2; i++) {
		fd[i] = open(argv[1], O_RDWR | O_NONBLOCK);
		assert(fd[i] >= 0 && ioctl(fd[i], VIDIOC_QUERYCAP, &caps) == 0);
		assert(strcmp((char *)caps.driver, "cixvmtest") == 0);
		assert((caps.device_caps & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING)) ==
		    (V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING));
		raw[i] = port(fd[i], out);
		coded[i] = port(fd[i], cap);
		memset(raw[i].p, 0x31 + i, raw[i].b.length);
		raw[i].b.timestamp.tv_sec = 59 + i;
		raw[i].b.timestamp.tv_usec = 43;
		raw[i].b.bytesused = raw[i].b.length;
		assert(ioctl(fd[i], VIDIOC_QBUF, &coded[i].b) == 0);
		assert(ioctl(fd[i], VIDIOC_STREAMON, &cap) == 0);
		assert(ioctl(fd[i], VIDIOC_DQBUF, &coded[i].b) == -1 && errno == EAGAIN);
		assert(ioctl(fd[i], VIDIOC_QBUF, &raw[i].b) == 0);
		assert(ioctl(fd[i], VIDIOC_STREAMON, &out) == 0);
	}
	for (i = 1; i >= 0; i--) {
		struct pollfd p = { .fd = fd[i], .events = POLLIN };
		assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLIN));
		assert(ioctl(fd[i], VIDIOC_DQBUF, &coded[i].b) == 0);
		assert(coded[i].b.bytesused == 16 && coded[i].b.sequence == 0 &&
		    coded[i].b.timestamp.tv_sec == 59 + i && coded[i].b.timestamp.tv_usec == 43 &&
		    (coded[i].b.flags & V4L2_BUF_FLAG_KEYFRAME));
		for (unsigned n = 0; n < 16; n++)
			assert(coded[i].p[n] == 0x31 + i);
		/* Switch to the blocking DQBUF path for OUTPUT and the final marker. */
		assert(fcntl(fd[i], F_SETFL, 0) == 0);
		assert(ioctl(fd[i], VIDIOC_DQBUF, &raw[i].b) == 0);
		assert(ioctl(fd[i], VIDIOC_ENCODER_CMD, &stop) == 0);
		assert(ioctl(fd[i], VIDIOC_QBUF, &coded[i].b) == 0);
		assert(ioctl(fd[i], VIDIOC_DQBUF, &coded[i].b) == 0 &&
		    (coded[i].b.flags & V4L2_BUF_FLAG_LAST) && coded[i].b.bytesused == 0);
		assert(ioctl(fd[i], VIDIOC_DQBUF, &coded[i].b) == -1 && errno == EPIPE);
		assert(ioctl(fd[i], VIDIOC_STREAMOFF, &cap) == 0);
		assert(ioctl(fd[i], VIDIOC_STREAMOFF, &out) == 0);
		assert(close(fd[i]) == 0 && coded[i].p[15] == 0x31 + i);
		assert(munmap(coded[i].p, coded[i].b.length) == 0);
		assert(munmap(raw[i].p, raw[i].b.length) == 0);
	}
	check_held_capture(argv[1]);
	check_async_failure(argv[1]);
	check_peer_after_close(argv[1]);
	puts("Two frontend sessions passed mapped transfer, PTS, poll, blocking DQBUF and EOS");
	return 0;
}
