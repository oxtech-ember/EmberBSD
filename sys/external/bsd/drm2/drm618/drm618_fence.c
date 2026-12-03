/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#include <drm/drm_drv.h>

#include <drm618_fence.h>

void
drm618_fence_hold_device(struct drm618_owned_fence *owned,
    struct drm_device *device, void (*driver_release)(struct dma_fence *))
{

	KASSERT(owned->base.ops->release == drm618_fence_release);
	KASSERT(device != NULL && driver_release != NULL);
	drm_dev_get(device);
	owned->device = device;
	owned->driver_release = driver_release;
}

void
drm618_fence_release(struct dma_fence *fence)
{
	struct drm618_owned_fence *owned = container_of(fence,
	    struct drm618_owned_fence, base);
	struct drm_device *device = owned->device;

	/* The callback can free the fence; use only the saved device afterwards. */
	owned->driver_release(fence);
	drm_dev_put(device);
}
