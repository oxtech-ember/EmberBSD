/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_MEM_H_
#define _DEV_IC_CIXVPU_M2M_MEM_H_

#include <sys/types.h>
#include <sys/videoio.h>
#include <dev/ic/cixvpu_queue.h>

struct uvm_object;

/* One set per open file, zero-initialized. Serialize all calls for that file. */
struct cixvpu_m2m_pool {
	struct cixvpu_queue queue;
	struct uvm_object *objects[CIXVPU_QUEUE_MAX];
	uint32_t sizeimage;
};
struct cixvpu_m2m_mem {
	struct cixvpu_m2m_pool output;  /* user-supplied NV12 */
	struct cixvpu_m2m_pool capture; /* user-visible compressed bytes */
};
int cixvpu_m2m_reqbufs(struct cixvpu_m2m_mem *, struct v4l2_requestbuffers *,
    uint64_t owner, uint32_t sizeimage);
int cixvpu_m2m_querybuf(struct cixvpu_m2m_mem *, struct v4l2_buffer *);
int cixvpu_m2m_map(struct cixvpu_m2m_mem *, off_t *, size_t, int,
    struct uvm_object **);
/* After workers have returned their buffers. Mappings may outlive the fd. */
int cixvpu_m2m_mem_close(struct cixvpu_m2m_mem *);

#endif
