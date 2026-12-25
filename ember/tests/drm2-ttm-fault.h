/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* The ioctls of the test driver drm2-ttm-fault.c (module ttmfault618). */

#ifndef _EMBER_DRM2_TTM_FAULT_H_
#define _EMBER_DRM2_TTM_FAULT_H_

#define TTMFAULT_NAME		"ttmfault"

struct drm_ttmfault_create {
	__u64	size;		/* in: bytes, page aligned */
	__u64	offset;		/* out: the mmap offset */
	__u32	handle;		/* out */
	__u32	pad;
};

/*
 * FENCE puts a fence with the usage KERNEL, which signals after ms, on the
 * object.  HOLD keeps the reservation of the object locked for ms.  Both take
 * the pages out of the user mappings, so the next access faults.
 */
struct drm_ttmfault_wait {
	__u32	handle;
	__u32	ms;
};

#define DRM_TTMFAULT_CREATE	0x00
#define DRM_TTMFAULT_FENCE	0x01
#define DRM_TTMFAULT_HOLD	0x02

#define DRM_IOCTL_TTMFAULT_CREATE	DRM_IOWR(DRM_COMMAND_BASE + \
	DRM_TTMFAULT_CREATE, struct drm_ttmfault_create)
#define DRM_IOCTL_TTMFAULT_FENCE	DRM_IOW(DRM_COMMAND_BASE + \
	DRM_TTMFAULT_FENCE, struct drm_ttmfault_wait)
#define DRM_IOCTL_TTMFAULT_HOLD		DRM_IOW(DRM_COMMAND_BASE + \
	DRM_TTMFAULT_HOLD, struct drm_ttmfault_wait)

#endif
