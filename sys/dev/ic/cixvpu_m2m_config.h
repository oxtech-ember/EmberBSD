/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_CONFIG_H_
#define _DEV_IC_CIXVPU_M2M_CONFIG_H_

#include <dev/ic/cixvpu_m2m_format.h>
#include <dev/ic/cixvpu_m2m_mem.h>

struct cixvpu_m2m_config {
	struct cixvpu_m2m_mem mem;
	struct cixvpu_m2m_format format;
	const struct cixvpu_m2m_format *layouts;
	size_t layout_count;
	uint64_t session;
};

/*
 * Per-file CPU state. The backend supplies its unique session ID, permanent
 * supported layouts and serialization. It performs stream start/stop and
 * returns all firmware-owned buffers before closing this backing.
 */
int cixvpu_m2m_config_init(struct cixvpu_m2m_config *, uint64_t,
    const struct cixvpu_m2m_format *, size_t);
int cixvpu_m2m_config_ioctl(struct cixvpu_m2m_config *, u_long, void *);

#endif
