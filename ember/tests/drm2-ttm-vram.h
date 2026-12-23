/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * The private ioctls of the test driver ttmvram618 (drm2-ttm-vram.c), shared
 * with its client (drm2-ttm-vram-client.c).  Include drm.h first.
 */

#ifndef _DRM2_TTM_VRAM_H_
#define	_DRM2_TTM_VRAM_H_

#define	TTMVRAM_NAME		"ttmvram"

/* The placements of TTM that the driver has. */
#define	TTMVRAM_SYSTEM		0
#define	TTMVRAM_VRAM		2

struct drm_ttmvram_place {
	__u32	handle;
	__u32	domain;		/* out for PLACE, in for MOVE */
};

#define	DRM_TTMVRAM_PLACE	0x00
#define	DRM_TTMVRAM_MOVE	0x01
#define	DRM_TTMVRAM_NO_IO	0x02

#define	DRM_IOCTL_TTMVRAM_PLACE		\
	DRM_IOWR(DRM_COMMAND_BASE + DRM_TTMVRAM_PLACE, struct drm_ttmvram_place)
#define	DRM_IOCTL_TTMVRAM_MOVE		\
	DRM_IOW(DRM_COMMAND_BASE + DRM_TTMVRAM_MOVE, struct drm_ttmvram_place)
/* nonzero: the driver refuses every io reservation of VRAM */
#define	DRM_IOCTL_TTMVRAM_NO_IO		\
	DRM_IOW(DRM_COMMAND_BASE + DRM_TTMVRAM_NO_IO, __u32)

#endif	/* _DRM2_TTM_VRAM_H_ */
