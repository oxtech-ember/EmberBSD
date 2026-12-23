/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915 (i915_driver.c, i915_gem_gtt.c,
 * gem/i915_gem_phys.c); the GPL original was not read.
 *
 * DMA of a device of the 6.18 layer.  A struct device is the opaque device_t of NetBSD, which has no bus_dma
 * tag to map with: the autoconfiguration glue gives the layer the tags of the device here, and the calls
 * dma_set_mask, dma_map_sg_attrs, dma_alloc_coherent... work through them (bus_dma only: no address
 * is assumed to be the bus address).
 */
#ifndef _DRM618_DMA_H_
#define _DRM618_DMA_H_

#include <sys/bus.h>

struct device;

/*
 * Give the device its tags: the one for 64 bit addresses (NULL if the bus has none) and the one of 32 bits
 * (NULL if there is none).  The masks start at 32 bits, as in Linux.  Calling it again replaces the tags
 * (what is mapped must be unmapped first).
 */
void	drm618_dma_set_tags(struct device *, bus_dma_tag_t, bus_dma_tag_t);

/* Streaming DMA for page lists. ENOENT means no registered device. */
int	drm618_dma_streaming(struct device *, bus_dma_tag_t *, uint64_t *);
int	drm618_dma_coherent(struct device *, bus_dma_tag_t *, uint64_t *);

/* At the detach of the device: forget it; what it left mapped or allocated is unmapped and freed, with a console line. */
void	drm618_dma_release(struct device *);

/*
 * What the layer has done for a device, for the checks of the layer: the maps of tables that are mapped now,
 * and the bus_dmamap_sync calls made (by the sync functions, and by the map and unmap of a table).
 */
unsigned	drm618_dma_maps(struct device *);
unsigned	drm618_dma_syncs(struct device *);

#endif	/* _DRM618_DMA_H_ */
