/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifdef _KERNEL
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#else
#include <errno.h>
#include <string.h>
#endif

#include "cixvpu_queue.h"

enum buffer_state {
	CIX_BUFFER_USER,
	CIX_BUFFER_QUEUED,
	CIX_BUFFER_ACTIVE,
	CIX_BUFFER_DONE
};

static void
fifo_push(struct cixvpu_queue_fifo *fifo, unsigned int index)
{
	unsigned int tail = (fifo->head + fifo->count) % CIXVPU_QUEUE_MAX;

	fifo->slot[tail] = index;
	fifo->count++;
}

static unsigned int
fifo_pop(struct cixvpu_queue_fifo *fifo)
{
	unsigned int index = fifo->slot[fifo->head];

	fifo->head = (fifo->head + 1) % CIXVPU_QUEUE_MAX;
	fifo->count--;
	return index;
}

int
cixvpu_queue_configure(struct cixvpu_queue *q, uint64_t owner, unsigned int count)
{
	if (q == NULL || owner == 0 || count > CIXVPU_QUEUE_MAX)
		return EINVAL;
	if (q->active != 0 || q->pending.count != 0 || q->done.count != 0)
		return EBUSY;
	/* Keep the submission serial across REQBUFS on this open file. */
	q->owner = owner;
	q->count = count;
	return 0;
}

int
cixvpu_queue_put(struct cixvpu_queue *q, unsigned int index)
{
	if (q == NULL || index >= q->count)
		return EINVAL;
	if (q->buffers[index].state != CIX_BUFFER_USER)
		return EBUSY;
	q->buffers[index].state = CIX_BUFFER_QUEUED;
	fifo_push(&q->pending, index);
	return 0;
}

int
cixvpu_queue_take(struct cixvpu_queue *q, struct cixvpu_ticket *ticket)
{
	unsigned int index;

	if (q == NULL || ticket == NULL)
		return EINVAL;
	if (q->pending.count == 0)
		return EAGAIN;
	if (q->sequence == UINT64_MAX)
		return EOVERFLOW;
	index = fifo_pop(&q->pending);
	q->buffers[index].state = CIX_BUFFER_ACTIVE;
	q->buffers[index].sequence = ++q->sequence;
	q->active++;
	ticket->owner = q->owner;
	ticket->sequence = q->sequence;
	ticket->index = index;
	return 0;
}

int
cixvpu_queue_complete(struct cixvpu_queue *q, const struct cixvpu_ticket *ticket)
{
	unsigned int index;

	if (q == NULL || ticket == NULL || ticket->owner != q->owner ||
	    ticket->index >= q->count)
		return EINVAL;
	index = ticket->index;
	if (q->buffers[index].state != CIX_BUFFER_ACTIVE ||
	    ticket->sequence != q->buffers[index].sequence)
		return EINVAL;
	q->buffers[index].state = CIX_BUFFER_DONE;
	q->active--;
	fifo_push(&q->done, index);
	return 0;
}

int
cixvpu_queue_get(struct cixvpu_queue *q, unsigned int *index)
{
	if (q == NULL || index == NULL)
		return EINVAL;
	if (q->done.count == 0)
		return EAGAIN;
	*index = fifo_pop(&q->done);
	q->buffers[*index].state = CIX_BUFFER_USER;
	return 0;
}

int
cixvpu_queue_cancel(struct cixvpu_queue *q)
{
	if (q == NULL)
		return EINVAL;
	if (q->active != 0)
		return EBUSY;
	memset(q->buffers, 0, sizeof(q->buffers));
	q->pending = (struct cixvpu_queue_fifo){0};
	q->done = (struct cixvpu_queue_fifo){0};
	return 0;
}
