/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifdef _KERNEL
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/systm.h>
#else
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#endif
#include "cixvpu_fw_plan.h"
#include "cixvpu_m2m_format.h"

static bool
cixvpu_m2m_valid_format(const struct cixvpu_m2m_format *fmt)
{
	return fmt->width != 0 && fmt->height != 0 && fmt->width <= 65535 &&
	    fmt->height <= 65535 && ((fmt->width | fmt->height) & 1) == 0 &&
	    fmt->stride >= fmt->width && (uint64_t)fmt->stride * fmt->height <=
	    CIXVPU_FW_SLOT_MAX_BYTES && fmt->bitstream != 0 &&
	    fmt->bitstream <= CIXVPU_FW_SLOT_MAX_BYTES;
}

int
cixvpu_m2m_getfmt(const struct cixvpu_m2m_format *fmt, struct v4l2_format *f)
{
	uint32_t type = f->type;
	struct v4l2_pix_format *pix = &f->fmt.pix;

	if (!cixvpu_m2m_valid_format(fmt) ||
	    (type != V4L2_BUF_TYPE_VIDEO_OUTPUT && type != V4L2_BUF_TYPE_VIDEO_CAPTURE))
		return EINVAL;
	memset(f, 0, sizeof(*f));
	f->type = type;
	pix->width = fmt->width;
	pix->height = fmt->height;
	pix->field = V4L2_FIELD_NONE;
	if (type == V4L2_BUF_TYPE_VIDEO_OUTPUT) {
		pix->pixelformat = V4L2_PIX_FMT_NV12;
		pix->bytesperline = fmt->stride;
		pix->sizeimage = fmt->stride * fmt->height + fmt->stride * (fmt->height / 2);
	} else {
		pix->pixelformat = V4L2_PIX_FMT_HEVC;
		pix->sizeimage = fmt->bitstream;
	}
	return 0;
}

static uint32_t
cixvpu_m2m_distance(uint32_t a, uint32_t b)
{
	return a > b ? a - b : b - a;
}

int
cixvpu_m2m_setfmt(struct cixvpu_m2m_format *fmt,
    const struct cixvpu_m2m_format *sizes, size_t n, struct v4l2_format *f)
{
	const struct cixvpu_m2m_format *selected = NULL;
	uint64_t best = UINT64_MAX;

	/* Coded size and buffer capacity come from the selected source layout. */
	if (f->type == V4L2_BUF_TYPE_VIDEO_CAPTURE)
		return cixvpu_m2m_getfmt(fmt, f);
	if (f->type != V4L2_BUF_TYPE_VIDEO_OUTPUT)
		return EINVAL;
	for (size_t i = 0; i < n; i++) {
		const struct cixvpu_m2m_format *candidate = &sizes[i];
		if (!cixvpu_m2m_valid_format(candidate))
			continue;
		uint64_t cost = (uint64_t)cixvpu_m2m_distance(candidate->width,
		    f->fmt.pix.width) + cixvpu_m2m_distance(candidate->height,
		    f->fmt.pix.height);
		if (cost < best) {
			best = cost;
			selected = candidate;
		}
	}
	if (selected == NULL)
		return EINVAL;
	*fmt = *selected;
	return cixvpu_m2m_getfmt(fmt, f);
}

int
cixvpu_m2m_tryfmt(const struct cixvpu_m2m_format *fmt,
    const struct cixvpu_m2m_format *sizes, size_t n, struct v4l2_format *f)
{
	struct cixvpu_m2m_format scratch = *fmt;

	return cixvpu_m2m_setfmt(&scratch, sizes, n, f);
}
