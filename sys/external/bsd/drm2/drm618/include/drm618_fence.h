/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _DRM618_FENCE_H_
#define _DRM618_FENCE_H_

#include <linux/dma-fence.h>

struct drm_device;

/* Keep the device until after a loadable driver's release callback returns. */
struct drm618_owned_fence {
	struct dma_fence base;
	struct drm_device *device;
	void (*driver_release)(struct dma_fence *);
};

/* Install ownership after dma_fence_init and before publishing any reference. */
void	drm618_fence_hold_device(struct drm618_owned_fence *, struct drm_device *,
	    void (*)(struct dma_fence *));
void	drm618_fence_release(struct dma_fence *);

#endif /* _DRM618_FENCE_H_ */
