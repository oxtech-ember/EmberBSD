/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/types.h>
#include <sys/errno.h>
#include <sys/poll.h>
#ifdef _KERNEL
#include <sys/systm.h>
#else
#include <string.h>
#endif
#include <dev/ic/cixvpu_m2m_stream.h>

static bool
running(const struct cixvpu_m2m_mem *m)
{
	return m->output.streaming && m->capture.streaming &&
	    !m->output.stopping && !m->capture.stopping;
}

static int
queue_buffer(struct cixvpu_m2m_mem *m, struct v4l2_buffer *b)
{
	struct cixvpu_m2m_pool *p = cixvpu_m2m_pool(m, b->type);
	struct cixvpu_m2m_meta meta = {0};
	int error;

	if (p == NULL || b->memory != V4L2_MEMORY_MMAP ||
	    b->index >= p->queue.count)
		return EINVAL;
	if (p->stopping)
		return EBUSY;
	if (p == &m->output) {
		if (m->drain == CIX_DRAIN_FAILED)
			return EIO;
		/* Single-planar uncompressed NV12 requires the complete image.
		 * As in V4L2 MMAP, a zero OUTPUT bytesused denotes full length. */
		if (b->bytesused != 0 && b->bytesused != p->sizeimage)
			return EINVAL;
		meta.bytesused = p->sizeimage;
		uint32_t source = b->flags & V4L2_BUF_FLAG_TSTAMP_SRC_MASK;
		if (source != V4L2_BUF_FLAG_TSTAMP_SRC_EOF && source != V4L2_BUF_FLAG_TSTAMP_SRC_SOE)
			return EINVAL;
		meta.timestamp.tv_sec = b->timestamp.tv_sec;
		meta.timestamp.tv_usec = b->timestamp.tv_usec;
		meta.flags = V4L2_BUF_FLAG_TIMESTAMP_COPY | source;
	}
	error = cixvpu_queue_put(&p->queue, b->index);
	if (error)
		return error;
	p->meta[b->index] = meta;
	return cixvpu_m2m_querybuf(m, b);
}

static int
dequeue_buffer(struct cixvpu_m2m_mem *m, struct v4l2_buffer *b)
{
	struct cixvpu_m2m_pool *p = cixvpu_m2m_pool(m, b->type);
	unsigned int index;
	int error;

	if (p == NULL || b->memory != V4L2_MEMORY_MMAP || !p->streaming)
		return EINVAL;
	if (p->stopping)
		return EBUSY;
	if (p == &m->capture && m->drain == CIX_DRAIN_DEQUEUED)
		return EPIPE;
	error = cixvpu_queue_get(&p->queue, &index);
	if (error) {
		if (error == EAGAIN && p == &m->capture &&
		    m->drain == CIX_DRAIN_FAILED)
			return EIO;
		return error;
	}
	b->index = index;
	error = cixvpu_m2m_querybuf(m, b);
	if (error == 0 && p == &m->capture && m->drain == CIX_DRAIN_LAST &&
	    index == m->last_index && (b->flags & V4L2_BUF_FLAG_LAST))
		m->drain = CIX_DRAIN_DEQUEUED;
	return error;
}

static int
set_stream(struct cixvpu_m2m_mem *m, uint32_t type, bool on)
{
	struct cixvpu_m2m_pool *p = cixvpu_m2m_pool(m, type);
	int error;

	if (p == NULL || p->queue.count == 0)
		return EINVAL;
	if (on) {
		if (p->stopping)
			return EBUSY;
		if (!p->streaming && p == &m->output) {
			if (m->drain == CIX_DRAIN_LAST || m->drain == CIX_DRAIN_DEQUEUED)
				m->drain = CIX_DRAIN_IDLE;
			else if (m->drain == CIX_DRAIN_REQUESTED || m->drain == CIX_DRAIN_SUBMITTED)
				m->restart_after_drain = true;
		}
		p->streaming = true;
		return 0;
	}
	/* Stop admitting work before testing outstanding ownership. The backend
	 * aborts or drains those tickets and retries after their actual return. */
	p->stopping = true;
	if (m->output.queue.active != 0 || m->capture.queue.active != 0)
		return EBUSY;
	error = cixvpu_queue_cancel(&p->queue);
	if (error)
		return error;
	p->streaming = p->stopping = false;
	p->next_sequence = 0;
	memset(p->meta, 0, sizeof(p->meta));
	m->drain_remaining = 0;
	m->restart_after_drain = false;
	if (p == &m->capture)
		m->drain = CIX_DRAIN_IDLE;
	return 0;
}

static int
encoder_command(struct cixvpu_m2m_mem *m, struct v4l2_encoder_cmd *c, bool try)
{
	if (c->flags != 0 || (c->cmd != V4L2_ENC_CMD_START &&
	    c->cmd != V4L2_ENC_CMD_STOP))
		return EINVAL;
	memset(&c->raw, 0, sizeof(c->raw));
	if (try)
		return 0;
	if (!running(m))
		return c->cmd == V4L2_ENC_CMD_STOP ? 0 : EINVAL;
	if (c->cmd == V4L2_ENC_CMD_STOP) {
		if (m->drain == CIX_DRAIN_FAILED)
			return EIO;
		if (m->drain != CIX_DRAIN_IDLE)
			return EBUSY;
		m->drain = CIX_DRAIN_REQUESTED;
		m->drain_remaining = m->output.queue.pending.count;
	} else {
		if (m->drain != CIX_DRAIN_IDLE && m->drain != CIX_DRAIN_DEQUEUED)
			return EBUSY;
		if (m->drain == CIX_DRAIN_DEQUEUED && (m->output.queue.active != 0 ||
		    m->output.queue.done.count != 0))
			return EBUSY;
		m->drain = CIX_DRAIN_IDLE;
	}
	return 0;
}

int
cixvpu_m2m_stream_ioctl(struct cixvpu_m2m_mem *m, u_long cmd, void *data)
{
	switch (cmd) {
	case VIDIOC_QBUF:
		return queue_buffer(m, data);
	case VIDIOC_DQBUF:
		return dequeue_buffer(m, data);
	case VIDIOC_STREAMON:
	case VIDIOC_STREAMOFF:
		return set_stream(m, *(uint32_t *)data, cmd == VIDIOC_STREAMON);
	case VIDIOC_ENCODER_CMD:
	case VIDIOC_TRY_ENCODER_CMD:
		return encoder_command(m, data, cmd == VIDIOC_TRY_ENCODER_CMD);
	default:
		return ENOTTY;
	}
}

static bool
has_buffers(const struct cixvpu_m2m_pool *p)
{
	return p->streaming && !p->stopping && (p->queue.pending.count != 0 ||
	    p->queue.active != 0 || p->queue.done.count != 0);
}

int
cixvpu_m2m_stream_poll(const struct cixvpu_m2m_mem *m, int events)
{
	int revents = 0;

	if ((events & (POLLIN | POLLRDNORM | POLLOUT | POLLWRNORM)) != 0 &&
	    !has_buffers(&m->output) && !has_buffers(&m->capture) &&
	    m->drain != CIX_DRAIN_DEQUEUED)
		return POLLERR;
	if (m->output.streaming && !m->output.stopping &&
	    m->output.queue.done.count != 0)
		revents |= events & (POLLOUT | POLLWRNORM);
	if (m->capture.streaming && !m->capture.stopping &&
	    (m->capture.queue.done.count != 0 || m->drain == CIX_DRAIN_DEQUEUED))
		revents |= events & (POLLIN | POLLRDNORM);
	if (m->drain == CIX_DRAIN_FAILED)
		revents |= POLLERR;
	return revents;
}

int
cixvpu_m2m_next(struct cixvpu_m2m_mem *m, struct cixvpu_m2m_job *job)
{
	struct cixvpu_m2m_job next = {0};
	struct cixvpu_m2m_meta *src, *dst;
	int error;

	if (!m->capture.streaming || m->output.stopping || m->capture.stopping)
		return EAGAIN;
	if (m->drain == CIX_DRAIN_REQUESTED && m->drain_remaining == 0) {
		/* Empty final CAPTURE: wait for earlier frames in both directions.
		 * The backend must acknowledge the drain before completing this job. */
		if (m->output.queue.active != 0 || m->capture.queue.active != 0)
			return EAGAIN;
		error = cixvpu_queue_take(&m->capture.queue, &next.capture);
		if (error)
			return error;
		next.drain = true;
		m->drain = CIX_DRAIN_SUBMITTED;
	} else {
		if (!m->output.streaming ||
		    (m->drain != CIX_DRAIN_IDLE && m->drain != CIX_DRAIN_REQUESTED))
			return EAGAIN;
		error = cixvpu_queue_take_pair(&m->output.queue, &next.output,
		    &m->capture.queue, &next.capture);
		if (error)
			return error;
		if (m->drain == CIX_DRAIN_REQUESTED)
			m->drain_remaining--;
		src = &m->output.meta[next.output.index];
		dst = &m->capture.meta[next.capture.index];
		src->sequence = m->output.next_sequence++;
		/* Keep PTS even if OUTPUT is dequeued and recycled immediately. */
		dst->timestamp = src->timestamp;
		dst->flags = src->flags;
	}
	*job = next;
	return 0;
}

int
cixvpu_m2m_output_done(struct cixvpu_m2m_mem *m, const struct cixvpu_ticket *t,
    bool failed)
{
	int error = cixvpu_queue_complete(&m->output.queue, t);

	if (error == 0 && failed)
		m->output.meta[t->index].flags |= V4L2_BUF_FLAG_ERROR;
	return error;
}

int
cixvpu_m2m_check_capture(const struct cixvpu_m2m_mem *m, const struct cixvpu_ticket *t,
    uint32_t bytes, uint32_t flags)
{
	const struct cixvpu_m2m_pool *p = &m->capture;
	const uint32_t types = V4L2_BUF_FLAG_KEYFRAME | V4L2_BUF_FLAG_PFRAME |
	    V4L2_BUF_FLAG_BFRAME;
	uint32_t frame = flags & types;
	bool last = (flags & V4L2_BUF_FLAG_LAST) != 0;
	bool failed = (flags & V4L2_BUF_FLAG_ERROR) != 0;

	if (!cixvpu_queue_active_ticket(&p->queue, t))
		return EINVAL;
	if ((flags & ~(types | V4L2_BUF_FLAG_LAST | V4L2_BUF_FLAG_ERROR)) != 0 ||
	    (frame & (frame - 1)) != 0 || bytes > p->sizeimage ||
	    (failed && (bytes != 0 || flags != V4L2_BUF_FLAG_ERROR)))
		return EINVAL;
	if (m->drain == CIX_DRAIN_SUBMITTED) {
		if ((!last && !failed) || bytes != 0 || frame != 0)
			return EINVAL;
	} else {
		if (bytes == 0 && !failed)
			return EINVAL;
		if (last && (m->drain != CIX_DRAIN_REQUESTED ||
		    m->drain_remaining != 0 || p->queue.active != 1))
			return EINVAL;
	}
	return 0;
}

int
cixvpu_m2m_capture_done(struct cixvpu_m2m_mem *m, const struct cixvpu_ticket *t,
    uint32_t bytes, uint32_t flags)
{
	struct cixvpu_m2m_pool *p = &m->capture;
	struct cixvpu_m2m_meta *meta;
	bool last = (flags & V4L2_BUF_FLAG_LAST) != 0;
	int error = cixvpu_m2m_check_capture(m, t, bytes, flags);
	if (error)
		return error;
	error = cixvpu_queue_complete(&p->queue, t);
	if (error)
		return error;
	meta = &p->meta[t->index];
	meta->bytesused = bytes;
	meta->flags |= flags;
	meta->sequence = p->next_sequence++;
	if (last) {
		m->last_index = t->index;
		m->drain = m->restart_after_drain ? CIX_DRAIN_IDLE : CIX_DRAIN_LAST;
		m->restart_after_drain = false;
	} else if (m->drain == CIX_DRAIN_SUBMITTED)
		m->drain = CIX_DRAIN_FAILED;
	return 0;
}
