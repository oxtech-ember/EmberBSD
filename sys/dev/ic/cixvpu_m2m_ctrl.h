/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_IC_CIXVPU_M2M_CTRL_H_
#define _DEV_IC_CIXVPU_M2M_CTRL_H_

#ifndef _KERNEL
#include <stdbool.h>
#endif
#include <sys/types.h>
#include <sys/videoio.h>

/* Serialized per open by the backend, together with its submitted frames. */
struct cixvpu_m2m_ctrl {
	struct v4l2_fract period;
	uint32_t fps_q16;
	uint32_t luma_samples, hevc_level, requested_level;
	int32_t bitrate;
	int32_t gop_size; /* With zero B frames the firmware P count is GOP - 1. */
	uint64_t idr_generation;
	bool force_idr;
};

void cixvpu_m2m_ctrl_init(struct cixvpu_m2m_ctrl *);
/* Apply the profile of a registered encoder layout after successful S_FMT. */
void cixvpu_m2m_ctrl_layout(struct cixvpu_m2m_ctrl *, uint32_t, uint32_t);
int cixvpu_m2m_ctrl_ioctl(struct cixvpu_m2m_ctrl *, u_long, void *);
/* Consume only after firmware accepts the corresponding non-drain input. */
uint64_t cixvpu_m2m_idr_pending(const struct cixvpu_m2m_ctrl *);
void cixvpu_m2m_idr_submitted(struct cixvpu_m2m_ctrl *, uint64_t);

#endif
