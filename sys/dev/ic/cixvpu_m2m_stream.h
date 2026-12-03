/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_STREAM_H_
#define _DEV_IC_CIXVPU_M2M_STREAM_H_

#include <dev/ic/cixvpu_m2m_mem.h>

struct cixvpu_m2m_job {
	struct cixvpu_ticket output, capture;
	/* A drain job has only a CAPTURE ticket and no source frame. */
	bool drain;
};

/*
 * Caller holds the per-open lock throughout each operation. DQBUF and next
 * never sleep. The backend wakes poll and blocking DQBUF after completions,
 * stream transitions and disconnection under the same lock.
 */
int cixvpu_m2m_stream_ioctl(struct cixvpu_m2m_mem *, u_long, void *);
int cixvpu_m2m_stream_poll(const struct cixvpu_m2m_mem *, int);
int cixvpu_m2m_next(struct cixvpu_m2m_mem *, struct cixvpu_m2m_job *);
/*
 * Complete only after the backend has returned ownership (including DMA
 * sync) for this specific ticket. LAST additionally attests encoder drain.
 * A regular CAPTURE accepts KEYFRAME, PFRAME or BFRAME as reported by the
 * backend, or ERROR with zero payload. A separate drain buffer is empty.
 */
int cixvpu_m2m_output_done(struct cixvpu_m2m_mem *, const struct cixvpu_ticket *,
    bool);
int cixvpu_m2m_check_capture(const struct cixvpu_m2m_mem *,
    const struct cixvpu_ticket *, uint32_t, uint32_t);
int cixvpu_m2m_capture_done(struct cixvpu_m2m_mem *, const struct cixvpu_ticket *,
    uint32_t, uint32_t);

#endif
