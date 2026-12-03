/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_QUEUE_H_
#define _DEV_IC_CIXVPU_QUEUE_H_

#ifdef _KERNEL
#include <sys/types.h>
#else
#include <stdbool.h>
#include <stdint.h>
#endif

#define CIXVPU_QUEUE_MAX 32

enum cixvpu_buffer_state {
	CIX_BUFFER_USER,
	CIX_BUFFER_QUEUED,
	CIX_BUFFER_ACTIVE,
	CIX_BUFFER_DONE
};

struct cixvpu_ticket {
	uint64_t owner;
	uint64_t sequence;
	unsigned int index;
};

struct cixvpu_queue_fifo {
	uint8_t slot[CIXVPU_QUEUE_MAX];
	unsigned int head, count;
};

/*
 * Embed one zero-initialized queue per direction per open file. The caller
 * serializes operations. Each direction receives its own nonzero owner ID,
 * unique across all live and retired queues that can still receive callbacks.
 * The owner stores its backing pages and frame metadata separately.
 */
struct cixvpu_queue {
	uint64_t owner, sequence;
	unsigned int count, active;
	struct {
		uint64_t sequence;
		enum cixvpu_buffer_state state;
	} buffers[CIXVPU_QUEUE_MAX];
	struct cixvpu_queue_fifo pending, done;
};

int cixvpu_queue_configure(struct cixvpu_queue *, uint64_t, unsigned int);
int cixvpu_queue_put(struct cixvpu_queue *, unsigned int);
int cixvpu_queue_take(struct cixvpu_queue *, struct cixvpu_ticket *);
/* Acquire both directions atomically under the caller's serialization. */
int cixvpu_queue_take_pair(struct cixvpu_queue *, struct cixvpu_ticket *,
    struct cixvpu_queue *, struct cixvpu_ticket *);
/* Check under the same lock that protects transfer and completion. */
bool cixvpu_queue_active_ticket(const struct cixvpu_queue *,
    const struct cixvpu_ticket *);
int cixvpu_queue_complete(struct cixvpu_queue *, const struct cixvpu_ticket *);
int cixvpu_queue_get(struct cixvpu_queue *, unsigned int *);
/* Returns EBUSY while any submitted buffer still awaits a backend return. */
int cixvpu_queue_cancel(struct cixvpu_queue *);

#endif
