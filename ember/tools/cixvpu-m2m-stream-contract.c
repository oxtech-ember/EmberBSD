/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/types.h>
#include <sys/poll.h>
#include <sys/videoio.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <dev/ic/cixvpu_m2m_stream.h>

static const uint32_t out = V4L2_BUF_TYPE_VIDEO_OUTPUT;
static const uint32_t cap = V4L2_BUF_TYPE_VIDEO_CAPTURE;

static struct v4l2_buffer
buf(uint32_t type, unsigned index)
{
	return (struct v4l2_buffer){ .type = type, .index = index,
	    .memory = V4L2_MEMORY_MMAP };
}

static void
alloc_pool(struct cixvpu_m2m_mem *m, uint32_t type, uint64_t owner)
{
	struct v4l2_requestbuffers req = { .count = 3, .type = type,
	    .memory = V4L2_MEMORY_MMAP };
	assert(cixvpu_m2m_reqbufs(m, &req, owner, 4096) == 0 && req.count == 3);
}

static void
setup(struct cixvpu_m2m_mem *m, uint64_t owner)
{
	alloc_pool(m, out, owner);
	alloc_pool(m, cap, owner + 1);
}

static int
stream(struct cixvpu_m2m_mem *m, unsigned long cmd, uint32_t type)
{
	return cixvpu_m2m_stream_ioctl(m, cmd, &type);
}

static void
enqueue(struct cixvpu_m2m_mem *m, uint32_t type, unsigned index, int pts)
{
	struct v4l2_buffer b = buf(type, index);
	b.bytesused = type == out ? 4096 : 0;
	b.timestamp.tv_sec = pts;
	b.timestamp.tv_usec = 21;
	b.flags = V4L2_BUF_FLAG_TSTAMP_SRC_SOE | V4L2_BUF_FLAG_KEYFRAME;
	assert(cixvpu_m2m_stream_ioctl(m, VIDIOC_QBUF, &b) == 0);
	assert((b.flags & (V4L2_BUF_FLAG_QUEUED | V4L2_BUF_FLAG_KEYFRAME)) ==
	    V4L2_BUF_FLAG_QUEUED);
}

static void
pair(struct cixvpu_m2m_mem *m, unsigned index, int pts)
{
	enqueue(m, out, index, pts);
	enqueue(m, cap, index, pts);
}

static void
check_drain_without_input(void)
{
	struct cixvpu_m2m_mem m = {0};
	struct cixvpu_m2m_job end;
	struct v4l2_encoder_cmd stop = { .cmd = V4L2_ENC_CMD_STOP };
	struct v4l2_buffer v = buf(cap, 0);
	struct v4l2_requestbuffers req = { .type = cap, .memory = V4L2_MEMORY_MMAP };

	setup(&m, 12);
	assert(stream(&m, VIDIOC_STREAMON, out) == 0);
	assert(stream(&m, VIDIOC_STREAMON, cap) == 0);
	assert(cixvpu_m2m_reqbufs(&m, &req, 13, 4096) == EBUSY);
	assert(cixvpu_m2m_stream_ioctl(&m, VIDIOC_ENCODER_CMD, &stop) == 0);
	assert(cixvpu_m2m_next(&m, &end) == EAGAIN);
	assert(stream(&m, VIDIOC_STREAMOFF, out) == 0);
	/* Even with OUTPUT stopped, signal the pending LAST once CAPTURE exists. */
	enqueue(&m, cap, 1, 0);
	assert(cixvpu_m2m_next(&m, &end) == 0 && end.drain);
	assert(cixvpu_m2m_capture_done(&m, &end.capture, 0, V4L2_BUF_FLAG_LAST) == 0);
	assert(stream(&m, VIDIOC_STREAMON, out) == 0);
	assert(cixvpu_m2m_stream_ioctl(&m, VIDIOC_DQBUF, &v) == 0 &&
	    (v.flags & V4L2_BUF_FLAG_LAST));
	assert(cixvpu_m2m_stream_ioctl(&m, VIDIOC_DQBUF, &v) == EAGAIN);
	enqueue(&m, cap, 1, 0);
	assert(cixvpu_m2m_stream_ioctl(&m, VIDIOC_ENCODER_CMD, &stop) == 0);
	assert(cixvpu_m2m_next(&m, &end) == 0 && end.drain);
	assert(cixvpu_m2m_capture_done(&m, &end.capture, 0, V4L2_BUF_FLAG_ERROR) == 0);
	assert(cixvpu_m2m_stream_poll(&m, POLLIN) == (POLLIN | POLLERR));
	assert(cixvpu_m2m_stream_ioctl(&m, VIDIOC_DQBUF, &v) == 0 &&
	    (v.flags & V4L2_BUF_FLAG_ERROR) && !(v.flags & V4L2_BUF_FLAG_LAST));
	assert(cixvpu_m2m_stream_ioctl(&m, VIDIOC_DQBUF, &v) == EIO);
	assert(stream(&m, VIDIOC_STREAMOFF, cap) == 0);
	assert(stream(&m, VIDIOC_STREAMOFF, out) == 0);
	assert(cixvpu_m2m_mem_close(&m) == 0);
}

int
main(void)
{
	struct cixvpu_m2m_mem a = {0}, b = {0};
	struct cixvpu_m2m_job first, second, foreign, other, end;
	struct v4l2_encoder_cmd stop = { .cmd = V4L2_ENC_CMD_STOP };
	struct v4l2_encoder_cmd start = { .cmd = V4L2_ENC_CMD_START };
	struct v4l2_buffer v;
	const int rw = POLLIN | POLLRDNORM | POLLOUT | POLLWRNORM;
	unsigned i;

	assert(stream(&a, VIDIOC_STREAMON, cap) == EINVAL);
	assert(cixvpu_m2m_stream_poll(&a, rw) == POLLERR);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_ENCODER_CMD, &stop) == 0);
	setup(&a, 2);
	setup(&b, 4);
	v = buf(out, 0);
	v.bytesused = 1024;
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_QBUF, &v) == EINVAL);
	v = buf(out, 0);
	v.memory = V4L2_MEMORY_USERPTR;
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_QBUF, &v) == EINVAL);
	v = buf(cap, 3);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_QBUF, &v) == EINVAL);
	pair(&a, 1, 19);
	pair(&a, 0, 23);
	pair(&b, 0, 30);
	assert(cixvpu_m2m_next(&a, &first) == EAGAIN);
	assert(stream(&a, VIDIOC_STREAMON, cap) == 0);
	assert(cixvpu_m2m_next(&a, &first) == EAGAIN);
	assert(stream(&a, VIDIOC_STREAMON, out) == 0);
	assert(stream(&b, VIDIOC_STREAMON, out) == 0);
	assert(stream(&b, VIDIOC_STREAMON, cap) == 0);
	assert(cixvpu_m2m_stream_poll(&a, rw) == 0);
	v = buf(out, 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == EAGAIN);
	assert(cixvpu_m2m_next(&a, &first) == 0 && first.output.index == 1);
	assert(cixvpu_queue_active_ticket(&a.output.queue, &first.output));
	assert(!cixvpu_queue_active_ticket(&a.capture.queue, &first.output));
	assert(cixvpu_m2m_next(&a, &second) == 0 && second.output.index == 0);
	assert(cixvpu_m2m_next(&a, &other) == EAGAIN);
	assert(cixvpu_m2m_next(&b, &foreign) == 0);
	assert(cixvpu_m2m_capture_done(&a, &foreign.capture, 8, 0) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &first.output, 8, 0) == EINVAL);
	assert(cixvpu_m2m_output_done(&a, &first.capture, false) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 4097, 0) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 0, 0) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 8,
	    V4L2_BUF_FLAG_LAST) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 8,
	    V4L2_BUF_FLAG_KEYFRAME | V4L2_BUF_FLAG_ERROR) == EINVAL);
	assert(cixvpu_m2m_output_done(&a, &first.output, false) == 0);
	assert(cixvpu_m2m_stream_poll(&a, rw) == (POLLOUT | POLLWRNORM));
	assert(!cixvpu_queue_active_ticket(&a.output.queue, &first.output));
	/* Reuse a returned OUTPUT before its CAPTURE comes back. */
	v = buf(out, 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    v.index == 1 && v.sequence == 0 && v.timestamp.tv_sec == 19);
	enqueue(&a, out, 1, 29);
	assert(cixvpu_m2m_capture_done(&a, &second.capture, 221, 0) == 0);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 777,
	    V4L2_BUF_FLAG_KEYFRAME) == 0);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 42, 0) == EINVAL);
	assert(cixvpu_m2m_stream_poll(&a, rw) == (POLLIN | POLLRDNORM));
	v = buf(cap, 1);
	assert(cixvpu_m2m_querybuf(&a, &v) == 0 && v.bytesused == 777 &&
	    (v.flags & (V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_KEYFRAME)) ==
	    (V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_KEYFRAME));
	/* Capture sequence is the dequeue order. PTS identifies the input. */
	v = buf(cap, 2);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    v.index == 0 && v.sequence == 0 && v.timestamp.tv_sec == 23 &&
	    v.timestamp.tv_usec == 21 && v.bytesused == 221);
	assert(!(v.flags & (V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_KEYFRAME)));
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    v.index == 1 && v.sequence == 1 && v.timestamp.tv_sec == 19 &&
	    (v.flags & V4L2_BUF_FLAG_TSTAMP_SRC_SOE) &&
	    (v.flags & V4L2_BUF_FLAG_TIMESTAMP_COPY) &&
	    (v.flags & V4L2_BUF_FLAG_KEYFRAME));

	enqueue(&a, cap, 1, 0);
	assert(cixvpu_m2m_next(&a, &other) == 0);
	assert(cixvpu_m2m_output_done(&a, &first.output, false) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &first.capture, 1, 0) == EINVAL);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_TRY_ENCODER_CMD, &stop) == 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_ENCODER_CMD, &stop) == 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_ENCODER_CMD, &stop) == EBUSY);
	/* A newly queued OUTPUT must wait for START beyond the STOP boundary. */
	enqueue(&a, out, 2, 45);
	enqueue(&a, cap, 2, 0);
	assert(cixvpu_m2m_next(&a, &end) == EAGAIN);
	assert(cixvpu_m2m_output_done(&a, &second.output, true) == 0);
	assert(cixvpu_m2m_output_done(&a, &other.output, false) == 0);
	assert(cixvpu_m2m_capture_done(&a, &other.capture, 0,
	    V4L2_BUF_FLAG_ERROR) == 0);
	assert(cixvpu_m2m_next(&a, &end) == 0 && end.drain &&
	    end.output.owner == 0 && end.capture.index == 2);
	assert(cixvpu_m2m_next(&a, &first) == EAGAIN);
	assert(cixvpu_m2m_capture_done(&a, &end.capture, 1, 0) == EINVAL);
	assert(cixvpu_m2m_capture_done(&a, &end.capture, 0, V4L2_BUF_FLAG_LAST) == 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_ENCODER_CMD, &start) == EBUSY);
	v = buf(cap, 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    (v.flags & V4L2_BUF_FLAG_ERROR) && !(v.flags & V4L2_BUF_FLAG_LAST));
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    (v.flags & V4L2_BUF_FLAG_LAST) && v.bytesused == 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == EPIPE);
	v = buf(out, 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    (v.flags & V4L2_BUF_FLAG_ERROR));
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0);
	v = buf(cap, 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_ENCODER_CMD, &start) == 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == EAGAIN);
	enqueue(&a, cap, 2, 0);
	assert(cixvpu_m2m_next(&a, &end) == 0 && !end.drain && end.output.index == 2);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_ENCODER_CMD, &stop) == 0);
	assert(cixvpu_m2m_output_done(&a, &end.output, false) == 0);
	assert(cixvpu_m2m_capture_done(&a, &end.capture, 91,
	    V4L2_BUF_FLAG_LAST | V4L2_BUF_FLAG_PFRAME) == 0);
	assert(cixvpu_m2m_stream_ioctl(&a, VIDIOC_DQBUF, &v) == 0 &&
	    (v.flags & V4L2_BUF_FLAG_LAST) && v.timestamp.tv_sec == 45 && v.bytesused == 91);
	assert(stream(&a, VIDIOC_STREAMOFF, cap) == 0);
	assert(stream(&a, VIDIOC_STREAMOFF, out) == 0);
	assert(cixvpu_m2m_mem_close(&a) == 0);

	/* Even if OUTPUT is back, a CAPTURE still held by the worker bars release. */
	assert(cixvpu_m2m_output_done(&b, &foreign.output, false) == 0);
	assert(stream(&b, VIDIOC_STREAMOFF, out) == EBUSY);
	assert(cixvpu_m2m_mem_close(&b) == EBUSY);
	assert(cixvpu_m2m_next(&b, &first) == EAGAIN);
	assert(stream(&b, VIDIOC_STREAMON, out) == EBUSY);
	assert(cixvpu_m2m_capture_done(&b, &foreign.capture, 32, 0) == 0);
	assert(stream(&b, VIDIOC_STREAMOFF, out) == 0);
	assert(stream(&b, VIDIOC_STREAMOFF, cap) == 0);
	/* One unavailable ticket must leave its peer's queue intact. */
	pair(&b, 0, 90);
	assert(stream(&b, VIDIOC_STREAMON, out) == 0);
	assert(stream(&b, VIDIOC_STREAMON, cap) == 0);
	b.capture.queue.sequence = UINT64_MAX;
	assert(cixvpu_m2m_next(&b, &first) == EOVERFLOW);
	assert(b.output.queue.active == 0 && b.output.queue.pending.count == 1);
	for (i = 0; i < 2; i++)
		assert(stream(&b, VIDIOC_STREAMOFF, i == 0 ? out : cap) == 0);
	assert(cixvpu_m2m_mem_close(&b) == 0);
	check_drain_without_input();
	puts("CIX V4L2 streaming, separate owner tickets, PTS, poll, EOS and stop passed");
	return 0;
}
