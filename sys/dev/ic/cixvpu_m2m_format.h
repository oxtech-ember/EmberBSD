/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_FORMAT_H_
#define _DEV_IC_CIXVPU_M2M_FORMAT_H_

#include <sys/types.h>
#include <sys/videoio.h>
#ifndef _KERNEL
#include <stdint.h>
#endif

/* Backend supplies complete layouts it can allocate and submit together. */
struct cixvpu_m2m_format {
	uint32_t width, height, stride, bitstream;
};
int cixvpu_m2m_getfmt(const struct cixvpu_m2m_format *, struct v4l2_format *);
int cixvpu_m2m_tryfmt(const struct cixvpu_m2m_format *,
    const struct cixvpu_m2m_format *, size_t, struct v4l2_format *);
int cixvpu_m2m_setfmt(struct cixvpu_m2m_format *,
    const struct cixvpu_m2m_format *, size_t, struct v4l2_format *);

#endif
