/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD, AI-assisted. Native DRM scanout lifetime bridge. */
#ifndef _SUN60I_A733_DRM_FRAME_H
#define _SUN60I_A733_DRM_FRAME_H

#include <drm/drm_fourcc.h>
#include <arm/sunxi/sun60i_a733_de352.h>

struct drm_gem_cma_object;
struct sun60i_a733_de352_client;
struct sun60i_a733_de352_state;
struct sun60i_a733_de352_completion;

struct sun60i_a733_drm_frame {
	uint32_t format, width, height, pitch, offset;
	uint64_t modifier;
	/* Used only for YUV formats. */
	struct sun60i_a733_de352_video video;
};

/*
 * The only plane lies on a black background. Premultiplied ARGB then has the
 * same colors as XRGB, so the display engine ignores the alpha byte.
 */
static inline bool
sun60i_a733_drm_format_ok(uint32_t format)
{

	return format == DRM_FORMAT_XRGB8888 || format == DRM_FORMAT_ARGB8888;
}

static inline bool
sun60i_a733_drm_video_ok(uint32_t format)
{

	return format == DRM_FORMAT_YUV420 || format == DRM_FORMAT_NV12;
}

/* The scanout formats: full-screen RGB and scaled video. */
static inline bool
sun60i_a733_drm_scanout_ok(uint32_t format)
{

	return sun60i_a733_drm_format_ok(format) ||
	    sun60i_a733_drm_video_ok(format);
}

/*
 * Call from a sleepable worker without DRM, reservation or provider locks.
 * The caller owns a GEM reference. The object must belong to this CMA driver.
 * Publish a pending shared fence before DE can read the frame. The fence
 * remains pending until the provider proves retirement or no DMA attempt.
 * A failed DMA attempt retains the GEM object and fence until reboot.
 * The completion output changes only on success. Return native errno values.
 */
int sun60i_a733_drm_frame_submit(struct sun60i_a733_de352_client *,
    const struct sun60i_a733_de352_state *, struct drm_gem_cma_object *,
    const struct sun60i_a733_drm_frame *,
    struct sun60i_a733_de352_completion *);
/*
 * Scan out the client buffer and complete at the flip edge. The worker must
 * finish the producer fence first. Success reports the first field that shows
 * the frame. It also releases the replaced buffer and signals its fence.
 * EALREADY means that the buffer is on screen. No DMA was attempted.
 */
int sun60i_a733_drm_frame_direct(struct sun60i_a733_de352_client *,
    const struct sun60i_a733_de352_state *, struct drm_gem_cma_object *,
    const struct sun60i_a733_drm_frame *,
    struct sun60i_a733_de352_completion *);
#endif
