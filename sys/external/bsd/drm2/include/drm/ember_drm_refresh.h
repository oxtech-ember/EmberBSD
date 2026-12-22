/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD, AI-assisted. Small changes of the refresh period. */
#ifndef _DRM_EMBER_DRM_REFRESH_H_
#define _DRM_EMBER_DRM_REFRESH_H_

#include <drm/drm.h>

/*
 * Lengthen or shorten each refresh period of an active output, so that the
 * screen follows a video source. The link to the monitor does not restart.
 * The driver applies whole steps from the next period. The caller can
 * alternate between two steps for a smaller mean change.
 *
 * Without the SET flag, the call only returns the limits. The first file that
 * sets an offset owns it until it closes. Others get EBUSY. An offset outside
 * of the limits gives ERANGE. A driver without support returns EOPNOTSUPP.
 */
#define DRM_EMBER_REFRESH_SET 0x1

struct drm_ember_refresh {
	__u32 flags;		/* in */
	__s32 offset_ns;	/* in */
	__s32 min_ns, max_ns;	/* out: limits of the offset */
	__u32 period_ns;	/* out: period without an offset */
	__u32 step_ns;		/* out */
};

#define DRM_EMBER_REFRESH 0x00
#define DRM_IOCTL_EMBER_REFRESH \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_EMBER_REFRESH, struct drm_ember_refresh)

#endif
