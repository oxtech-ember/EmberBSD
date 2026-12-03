/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_TRANSFER_H_
#define _DEV_IC_CIXVPU_M2M_TRANSFER_H_

#include <sys/types.h>

struct cixvpu_m2m_mem;
struct cixvpu_ticket;

/*
 * In process context with the per-file sleep lock held, copy between an
 * active MMAP buffer and separate kernel storage. The input size includes
 * all row padding. Capture size is the number of bytes actually produced.
 * An error leaves the ticket active. Discard any partial copy on error.
 */
int cixvpu_m2m_read_input(struct cixvpu_m2m_mem *,
    const struct cixvpu_ticket *, void *, size_t);
int cixvpu_m2m_write_capture(struct cixvpu_m2m_mem *,
    const struct cixvpu_ticket *, const void *, size_t);

#endif
