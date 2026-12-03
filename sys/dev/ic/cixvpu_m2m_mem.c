/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/errno.h>
#include <sys/mman.h>
#include <sys/systm.h>

#include <uvm/uvm_extern.h>
#include <uvm/uvm_object.h>
#include <uvm/uvm_aobj.h>
#include <dev/ic/cixvpu_m2m_mem.h>
#include <dev/ic/cixvpu_fw_plan.h>

/* Two 4 MiB firmware leaves cover the largest contiguous NV12 user view. */
#define CIXVPU_MMAP_STRIDE (2U * CIXVPU_FW_SLOT_MAX_BYTES)
#define CIXVPU_MMAP_CAPTURE (CIXVPU_QUEUE_MAX * CIXVPU_MMAP_STRIDE)

struct cixvpu_m2m_pool *
cixvpu_m2m_pool(struct cixvpu_m2m_mem *mem, uint32_t type)
{
	switch (type) {
	case V4L2_BUF_TYPE_VIDEO_OUTPUT:
		return &mem->output;
	case V4L2_BUF_TYPE_VIDEO_CAPTURE:
		return &mem->capture;
	default:
		return NULL;
	}
}

static void
cixvpu_m2m_put_objects(struct cixvpu_m2m_pool *pool)
{
	for (unsigned int i = 0; i < CIXVPU_QUEUE_MAX; i++) {
		if (pool->objects[i] != NULL) {
			uao_detach(pool->objects[i]);
			pool->objects[i] = NULL;
		}
	}
}

int
cixvpu_m2m_reqbufs(struct cixvpu_m2m_mem *mem, struct v4l2_requestbuffers *req,
    uint64_t owner, uint32_t sizeimage)
{
	struct cixvpu_m2m_pool *pool = cixvpu_m2m_pool(mem, req->type);
	unsigned int count = MIN(req->count, CIXVPU_QUEUE_MAX);
	int error;

	if (pool == NULL || req->memory != V4L2_MEMORY_MMAP || owner == 0 ||
	    (count != 0 && (sizeimage == 0 || sizeimage > CIXVPU_MMAP_STRIDE)))
		return EINVAL;
	if (pool->streaming || pool->stopping)
		return EBUSY;
	for (unsigned int i = 0; i < pool->queue.count; i++) {
		if (atomic_load_relaxed(&pool->objects[i]->uo_refs) != 1)
			return EBUSY;
	}
	error = cixvpu_queue_configure(&pool->queue, owner, count);
	if (error)
		return error;
	cixvpu_m2m_put_objects(pool);
	/* uao_create allocates with KM_SLEEP. User mappings fault in zeroed pages. */
	for (unsigned int i = 0; i < count; i++)
		pool->objects[i] = uao_create(round_page(sizeimage), 0);
	memset(pool->meta, 0, sizeof(pool->meta));
	pool->sizeimage = count != 0 ? sizeimage : 0;
	req->count = count;
	memset(req->reserved, 0, sizeof(req->reserved));
	return 0;
}

int
cixvpu_m2m_querybuf(struct cixvpu_m2m_mem *mem, struct v4l2_buffer *b)
{
	struct cixvpu_m2m_pool *pool = cixvpu_m2m_pool(mem, b->type);
	uint32_t index = b->index, type = b->type;
	uint32_t base = type == V4L2_BUF_TYPE_VIDEO_CAPTURE ? CIXVPU_MMAP_CAPTURE : 0;

	if (pool == NULL || index >= pool->queue.count)
		return EINVAL;
	memset(b, 0, sizeof(*b));
	b->index = index;
	b->type = type;
	b->memory = V4L2_MEMORY_MMAP;
	b->field = V4L2_FIELD_NONE;
	b->length = pool->sizeimage;
	b->timestamp = pool->meta[index].timestamp;
	b->sequence = pool->meta[index].sequence;
	b->bytesused = pool->meta[index].bytesused;
	b->flags = pool->meta[index].flags;
	b->m.offset = base + CIXVPU_MMAP_STRIDE * index;
	switch (pool->queue.buffers[index].state) {
	case CIX_BUFFER_QUEUED:
	case CIX_BUFFER_ACTIVE:
		b->flags |= V4L2_BUF_FLAG_QUEUED;
		break;
	case CIX_BUFFER_DONE:
		b->flags |= V4L2_BUF_FLAG_DONE;
		break;
	case CIX_BUFFER_USER:
		break;
	}
	if (atomic_load_relaxed(&pool->objects[index]->uo_refs) > 1)
		b->flags |= V4L2_BUF_FLAG_MAPPED;
	return 0;
}

int
cixvpu_m2m_map(struct cixvpu_m2m_mem *mem, off_t *offset, size_t size,
    int prot, struct uvm_object **object)
{
	struct cixvpu_m2m_pool *pool;
	unsigned int index;
	uint32_t relative, within;
	vsize_t rounded;

	if (*offset < 0 || (uint64_t)*offset >= 2 * CIXVPU_MMAP_CAPTURE ||
	    (*offset & PAGE_MASK) != 0 || size == 0)
		return EINVAL;
	if (prot & PROT_EXEC)
		return EACCES;
	relative = (uint32_t)*offset;
	if (relative >= CIXVPU_MMAP_CAPTURE) {
		pool = &mem->capture;
		relative -= CIXVPU_MMAP_CAPTURE;
	} else
		pool = &mem->output;
	index = relative / CIXVPU_MMAP_STRIDE;
	within = relative % CIXVPU_MMAP_STRIDE;
	rounded = round_page(pool->sizeimage);
	if (index >= pool->queue.count || within >= rounded || size > rounded - within)
		return EINVAL;
	uao_reference(pool->objects[index]);
	*object = pool->objects[index];
	*offset = within;
	return 0;
}

int
cixvpu_m2m_mem_close(struct cixvpu_m2m_mem *mem)
{
	/* Check both directions before dropping any object references. */
	if (mem->output.queue.active != 0 || mem->capture.queue.active != 0)
		return EBUSY;
	cixvpu_m2m_put_objects(&mem->capture);
	cixvpu_m2m_put_objects(&mem->output);
	memset(mem, 0, sizeof(*mem));
	return 0;
}
