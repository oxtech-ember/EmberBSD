/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Shadow of <linux/dma-mapping.h> for the 6.18 core: the
 * calls on a table and a struct device that drm_prime.c of dist618 (MIT) and
 * the i915 driver make.  A struct device here is the opaque device_t of
 * NetBSD: it has no bus_dma tag of its own, so the glue of a device gives the
 * layer its tags (drm618_dma.h) and the calls below work through them
 * (drm618_dma.c).  A device without tags is refused, said once.
 */

#ifndef _DRM618_LINUX_DMA_MAPPING_H_
#define _DRM618_LINUX_DMA_MAPPING_H_

#include_next <linux/dma-mapping.h>

struct device;
struct scatterlist;
struct sg_table;

/*
 * What a table says before it is mapped, and after it is unmapped: no bus
 * address (this value, as Linux names it for a failed mapping) and no length.
 * The physical address is never put in its place.
 */
#ifndef DMA_MAPPING_ERROR
#define	DMA_MAPPING_ERROR	(~(dma_addr_t)0)
#endif

/*
 * No limit on the size of one mapping is known: SIZE_MAX, as Linux answers for none.  Not 0: the i915 driver takes the
 * answer as the size of a segment, and its page loop does not move on for a segment of no pages.
 */
static inline size_t
dma_max_mapping_size(struct device *dev __unused)
{

	return SIZE_MAX;
}

/* The masks (-EIO: the device has no tags, the mask is empty or beyond what its tags reach). */
int	dma_set_mask(struct device *, uint64_t);
int	dma_set_coherent_mask(struct device *, uint64_t);

/*
 * The largest segment that a mapping of the device makes; a table whose entries need more
 * segments than it has (an entry longer than the limit is cut) is refused.  Not set: no
 * limit (Linux says 64 KiB for a device that never set one; the i915 driver sets UINT_MAX, and a mapped
 * segment is never longer than UINT_MAX: sg_dma_len is an unsigned int).
 * 0, or -EIO for a device without tags.
 */
int	dma_set_max_seg_size(struct device *, unsigned int);

/*
 * A table is mapped by the bus_dma map of its device: the entries that follow each other in memory
 * are merged, the mapped entries come first and carry the bus address and the length of each segment
 * (sg_dma_address, sg_dma_len), the rest have no length; the number of mapped entries is nents of the
 * table (dma_map_sgtable) or the result (dma_map_sg_attrs).  Refused, with a console line, when a
 * device has no tags (dma_map_sgtable: -EOPNOTSUPP), when an entry has no page, is empty or lies above
 * the mask of the device, or when the device has fewer segments than the table needs (-EIO); the table
 * stays unmapped.  dma_map_sg_attrs answers 0 for every refusal.  The unmap gives the map back and puts
 * the table in the state of one that was never mapped; a table that is not mapped is said once.
 */
int	dma_map_sgtable(struct device *, struct sg_table *,
	    enum dma_data_direction, unsigned long);
void	dma_unmap_sgtable(struct device *, struct sg_table *,
	    enum dma_data_direction, unsigned long);
int	dma_map_sg_attrs(struct device *, struct scatterlist *, int, int, unsigned long);
void	dma_unmap_sg(struct device *, struct scatterlist *, int, int);

/*
 * The hand-over of a mapped table between the CPU and the device: bus_dmamap_sync on its map, as the
 * direction says.  A table that is not mapped is said once.
 */
void	dma_sync_sg_for_cpu(struct device *, struct scatterlist *, int, enum dma_data_direction);
void	dma_sync_sg_for_device(struct device *, struct scatterlist *, int, enum dma_data_direction);
void	dma_sync_sgtable_for_cpu(struct device *, struct sg_table *, enum dma_data_direction);
void	dma_sync_sgtable_for_device(struct device *, struct sg_table *, enum dma_data_direction);

void	*dma_alloc_coherent(struct device *, size_t, dma_addr_t *, gfp_t);
void	dma_free_coherent(struct device *, size_t, void *, dma_addr_t);

/*
 * Single DMA ranges returned by dma_alloc_noncoherent, in thread context.
 * Allocation uses the coherent mask and needs sleepable flags. Sync with
 * the same direction and a range inside the allocation. Finish device
 * access before freeing the buffer.
 */
void	*dma_alloc_noncoherent(struct device *, size_t, dma_addr_t *,
	    enum dma_data_direction, gfp_t);
void	dma_free_noncoherent(struct device *, size_t, void *, dma_addr_t,
	    enum dma_data_direction);
void	dma_sync_single_for_device(struct device *, dma_addr_t, size_t,
	    enum dma_data_direction);
void	dma_sync_single_for_cpu(struct device *, dma_addr_t, size_t,
	    enum dma_data_direction);

#endif	/* _DRM618_LINUX_DMA_MAPPING_H_ */
