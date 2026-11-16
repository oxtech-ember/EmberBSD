/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915 (i915_driver.c i915_set_dma_info,
 * i915_gem_gtt.c, gem/i915_gem_phys.c) and what they do with the results, bus_dma(9) and the 5.6 port's
 * pci/drm_pci.c for the use of the tags (BSD); the GPL original was not read.
 *
 * DMA of the devices of the 6.18 layer through bus_dma (drm618_dma.h): the address that the device uses is the one
 * that bus_dma gives, never the physical address assumed to be it.
 *
 *   - dma_set_mask and dma_set_coherent_mask record the mask; a mask that the tags of the device cannot reach (a
 *     64 bit one with a 32 bit tag only), an empty one, or a device without tags is -EIO and said once.
 *   - dma_map_sg_attrs maps a table whose entries are pages: one bus_dma map, loaded from the physical
 *     segments of the entries (bus_dmamap_load_raw); the result goes into the first entries (sg_dma_address and
 *     sg_dma_len; the entries that follow have length 0, as Linux leaves them when it merges) and the number of
 *     them is returned.  An entry above the mask is not mapped: the call returns 0 and says so once (bus_dma
 *     would bounce it, and nothing here copies a bounce buffer back).  The same for an entry without a
 *     page.  dma_unmap_sg undoes the map; a table that is not mapped is said once.
 *   - dma_alloc_coherent allocates zeroed memory (bus_dmamem_alloc on the 32 bit tag for a mask of 32 bits or less, which
 *     bounds the memory; the address is checked against the mask) below the coherent mask, maps it into the
 *     kernel (coherent) and loads a map for its bus address; NULL, said once, when there is no such memory.
 *     dma_free_coherent gives it back.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/systm.h>

#include <drm618_dma.h>
#include <drm618_refused.h>
#include <drm618_statics.h>
#include <linux/dma-mapping.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/scatterlist.h>
#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

DEFINE_MUTEX(drm618_dma_lock);

struct dma_map {
	LIST_ENTRY(dma_map)	link;
	struct scatterlist	*sgl;
	bus_dmamap_t		map;
	bus_dma_tag_t		tag;
};

struct dma_alloc {
	LIST_ENTRY(dma_alloc)	link;
	void			*kva;
	size_t			size;
	bus_dma_segment_t	seg;
	int			rseg;
	bus_dmamap_t		map;
	bus_dma_tag_t		tag;
};

struct dma_dev {
	LIST_ENTRY(dma_dev)	link;
	struct device		*dev;
	bus_dma_tag_t		t64, t32;
	uint64_t		mask, cmask;
	LIST_HEAD(, dma_map)	maps;
	LIST_HEAD(, dma_alloc)	allocs;
};

static LIST_HEAD(, dma_dev) dma_devs = LIST_HEAD_INITIALIZER(dma_devs);

/* the record of a device, with the lock held */
static struct dma_dev *
dd_find(struct device *dev)
{
	struct dma_dev *dd;

	LIST_FOREACH(dd, &dma_devs, link)
		if (dd->dev == dev)
			return dd;
	return NULL;
}

void
drm618_dma_set_tags(struct device *dev, bus_dma_tag_t t64, bus_dma_tag_t t32)
{
	struct dma_dev *dd, *nd;

	nd = kmem_zalloc(sizeof(*nd), KM_SLEEP);
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd == NULL) {
		dd = nd;
		nd = NULL;
		dd->dev = dev;
		dd->mask = dd->cmask = DMA_BIT_MASK(32);
		LIST_INIT(&dd->maps);
		LIST_INIT(&dd->allocs);
		LIST_INSERT_HEAD(&dma_devs, dd, link);
	}
	dd->t64 = t64;
	dd->t32 = t32;
	mutex_unlock(&drm618_dma_lock);
	if (nd != NULL)
		kmem_free(nd, sizeof(*nd));
}

static void
dd_free_maps(struct dma_dev *dd)
{
	struct dma_map *m;
	struct dma_alloc *a;

	while ((m = LIST_FIRST(&dd->maps)) != NULL) {
		printf("drm618: a DMA map of a table is left at the end of the device, unmapped\n");
		LIST_REMOVE(m, link);
		bus_dmamap_unload(m->tag, m->map);
		bus_dmamap_destroy(m->tag, m->map);
		kmem_free(m, sizeof(*m));
	}
	while ((a = LIST_FIRST(&dd->allocs)) != NULL) {
		printf("drm618: coherent DMA memory is left at the end of the device, freed\n");
		LIST_REMOVE(a, link);
		bus_dmamap_unload(a->tag, a->map);
		bus_dmamap_destroy(a->tag, a->map);
		bus_dmamem_unmap(a->tag, a->kva, a->size);
		bus_dmamem_free(a->tag, &a->seg, a->rseg);
		kmem_free(a, sizeof(*a));
	}
}

void
drm618_dma_release(struct device *dev)
{
	struct dma_dev *dd;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL)
		LIST_REMOVE(dd, link);
	mutex_unlock(&drm618_dma_lock);
	if (dd == NULL)
		return;
	dd_free_maps(dd);
	kmem_free(dd, sizeof(*dd));
}

/* the tags and masks of a device, copied: 0 if it has none */
static int
dd_get(struct device *dev, bus_dma_tag_t *tagp, uint64_t *maskp, uint64_t *cmaskp)
{
	struct dma_dev *dd;
	int ok = 0;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL && (dd->t64 != NULL || dd->t32 != NULL)) {
		*tagp = dd->t64 != NULL ? dd->t64 : dd->t32;
		if (maskp != NULL)
			*maskp = dd->mask;
		if (cmaskp != NULL)
			*cmaskp = dd->cmask;
		ok = 1;
	}
	mutex_unlock(&drm618_dma_lock);
	return ok;
}

static int
dd_set_mask(struct device *dev, uint64_t mask, bool coherent)
{
	struct dma_dev *dd;
	unsigned reach = 0;
	int ret = -EIO, why = 0;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd == NULL || (dd->t64 == NULL && dd->t32 == NULL))
		why = 1;
	else if (mask == 0)
		why = 2;
	else {
		reach = dd->t64 != NULL ? 64 : 32;
		if (reach < 64 && mask > DMA_BIT_MASK(reach))
			why = 3;
		else {
			if (coherent)
				dd->cmask = mask;
			else
				dd->mask = mask;
			ret = 0;
		}
	}
	mutex_unlock(&drm618_dma_lock);
	switch (why) {
	case 1:
		if (coherent)
			DRM618_REFUSE_AS("dma_set_coherent_mask", "the device has no DMA tag");
		else
			DRM618_REFUSE_AS("dma_set_mask", "the device has no DMA tag");
		break;
	case 2:
		if (coherent)
			DRM618_REFUSE_AS("dma_set_coherent_mask", "an empty DMA mask");
		else
			DRM618_REFUSE_AS("dma_set_mask", "an empty DMA mask");
		break;
	case 3:
		if (coherent)
			DRM618_REFUSE_AS("dma_set_coherent_mask", "the DMA mask is beyond what the tag of the device reaches");
		else
			DRM618_REFUSE_AS("dma_set_mask", "the DMA mask is beyond what the tag of the device reaches");
		break;
	}
	return ret;
}

int
dma_set_mask(struct device *dev, uint64_t mask)
{

	return dd_set_mask(dev, mask, false);
}

int
dma_set_coherent_mask(struct device *dev, uint64_t mask)
{

	return dd_set_mask(dev, mask, true);
}

int
dma_map_sg_attrs(struct device *dev, struct scatterlist *sgl, int nents, int dir __unused,
    unsigned long attrs __unused)
{
	bus_dma_tag_t tag;
	uint64_t mask;
	bus_dma_segment_t *segs;
	bus_dmamap_t map;
	struct scatterlist *sg;
	struct dma_map *m;
	bus_size_t total = 0, maxlen = 0;
	int i, error;

	if (nents <= 0)
		return 0;
	if (!dd_get(dev, &tag, &mask, NULL)) {
		DRM618_REFUSE("the device has no DMA tag");
		return 0;
	}
	segs = kmem_zalloc(nents * sizeof(*segs), KM_SLEEP);
	for (i = 0, sg = sgl; i < nents && sg != NULL; i++, sg = sg_next(sg)) {
		paddr_t pa;

		if (sg_page(sg) == NULL) {
			DRM618_REFUSE("a table entry without a page is not mapped");
			goto fail;
		}
		pa = sg_phys(sg);
		if (sg->length == 0 || (uint64_t)pa + sg->length - 1 > mask) {
			DRM618_REFUSE("a table entry above the DMA mask (or empty) is not mapped");
			goto fail;
		}
		segs[i].ds_addr = pa;
		segs[i].ds_len = sg->length;
		total += sg->length;
		if (sg->length > maxlen)
			maxlen = sg->length;
	}
	if (i != nents) {
		DRM618_REFUSE("a table that is shorter than its count");
		goto fail;
	}
	error = bus_dmamap_create(tag, total, nents, maxlen, 0, BUS_DMA_WAITOK, &map);
	if (error != 0) {
		DRM618_REFUSE("no DMA map for the table");
		goto fail;
	}
	error = bus_dmamap_load_raw(tag, map, segs, nents, total, BUS_DMA_WAITOK);
	if (error != 0 || map->dm_nsegs > nents) {
		if (error == 0)
			bus_dmamap_unload(tag, map);
		bus_dmamap_destroy(tag, map);
		DRM618_REFUSE("the DMA map of the table could not be loaded");
		goto fail;
	}
	for (i = 0, sg = sgl; i < nents; i++, sg = sg_next(sg)) {
		if (i < map->dm_nsegs) {
			sg_dma_address(sg) = map->dm_segs[i].ds_addr;
			sg_dma_len(sg) = map->dm_segs[i].ds_len;
		} else {
			sg_dma_address(sg) = 0;
			sg_dma_len(sg) = 0;
		}
	}
	m = kmem_zalloc(sizeof(*m), KM_SLEEP);
	m->sgl = sgl;
	m->map = map;
	m->tag = tag;
	i = map->dm_nsegs;
	mutex_lock(&drm618_dma_lock);
	{
		struct dma_dev *dd = dd_find(dev);

		if (dd != NULL)
			LIST_INSERT_HEAD(&dd->maps, m, link);
		else {
			mutex_unlock(&drm618_dma_lock);
			bus_dmamap_unload(tag, map);
			bus_dmamap_destroy(tag, map);
			kmem_free(m, sizeof(*m));
			kmem_free(segs, nents * sizeof(*segs));
			return 0;
		}
	}
	mutex_unlock(&drm618_dma_lock);
	kmem_free(segs, nents * sizeof(*segs));
	return i;
fail:
	kmem_free(segs, nents * sizeof(*segs));
	return 0;
}

void
dma_unmap_sg(struct device *dev, struct scatterlist *sgl, int nents __unused, int dir __unused)
{
	struct dma_dev *dd;
	struct dma_map *m = NULL;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		LIST_FOREACH(m, &dd->maps, link)
			if (m->sgl == sgl)
				break;
		if (m != NULL)
			LIST_REMOVE(m, link);
	}
	mutex_unlock(&drm618_dma_lock);
	if (m == NULL) {
		DRM618_REFUSE("the unmap of a table that is not mapped");
		return;
	}
	bus_dmamap_unload(m->tag, m->map);
	bus_dmamap_destroy(m->tag, m->map);
	kmem_free(m, sizeof(*m));
}

void *
dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *handle, gfp_t gfp __unused)
{
	bus_dma_tag_t tag;
	uint64_t cmask;
	struct dma_alloc *a;
	struct dma_dev *dd;
	void *kva;
	int error;

	/* memory below a mask of 32 bits or less comes from the 32 bit tag, when there is one */
	if (size == 0 || !dd_get(dev, &tag, NULL, &cmask)) {
		DRM618_REFUSE("no coherent memory: no DMA tag for the device, or no size");
		return NULL;
	}
	size = roundup2(size, PAGE_SIZE);
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL && dd->t32 != NULL && cmask <= 0xffffffffULL)
		tag = dd->t32;
	mutex_unlock(&drm618_dma_lock);
	a = kmem_zalloc(sizeof(*a), KM_SLEEP);
	a->size = size;
	a->tag = tag;
	error = bus_dmamem_alloc(tag, size, PAGE_SIZE, 0, &a->seg, 1, &a->rseg, BUS_DMA_WAITOK);
	if (error != 0) {
		DRM618_REFUSE("no memory for coherent DMA");
		goto fail0;
	}
	/* the tag bounds the memory, not the mask: a mask below the tag's reach is checked */
	if ((uint64_t)a->seg.ds_addr + size - 1 > cmask) {
		DRM618_REFUSE("no memory below the coherent DMA mask");
		goto fail1;
	}
	error = bus_dmamem_map(tag, &a->seg, a->rseg, size, &kva, BUS_DMA_WAITOK | BUS_DMA_COHERENT);
	if (error != 0) {
		DRM618_REFUSE("the coherent memory could not be mapped");
		goto fail1;
	}
	memset(kva, 0, size);
	error = bus_dmamap_create(tag, size, 1, size, 0, BUS_DMA_WAITOK, &a->map);
	if (error != 0) {
		DRM618_REFUSE("no DMA map for the coherent memory");
		goto fail2;
	}
	error = bus_dmamap_load(tag, a->map, kva, size, NULL, BUS_DMA_WAITOK);
	if (error != 0 || a->map->dm_segs[0].ds_addr + size - 1 > cmask) {
		if (error == 0)
			bus_dmamap_unload(tag, a->map);
		DRM618_REFUSE("the coherent memory could not be loaded below the mask");
		goto fail3;
	}
	a->kva = kva;
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd == NULL) {
		mutex_unlock(&drm618_dma_lock);
		bus_dmamap_unload(tag, a->map);
		goto fail3;
	}
	LIST_INSERT_HEAD(&dd->allocs, a, link);
	mutex_unlock(&drm618_dma_lock);
	if (handle != NULL)
		*handle = a->map->dm_segs[0].ds_addr;
	return kva;
fail3:
	bus_dmamap_destroy(tag, a->map);
fail2:
	bus_dmamem_unmap(tag, kva, size);
fail1:
	bus_dmamem_free(tag, &a->seg, a->rseg);
fail0:
	kmem_free(a, sizeof(*a));
	return NULL;
}

void
dma_free_coherent(struct device *dev, size_t size __unused, void *cpu_addr, dma_addr_t handle __unused)
{
	struct dma_dev *dd;
	struct dma_alloc *a = NULL;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		LIST_FOREACH(a, &dd->allocs, link)
			if (a->kva == cpu_addr)
				break;
		if (a != NULL)
			LIST_REMOVE(a, link);
	}
	mutex_unlock(&drm618_dma_lock);
	if (a == NULL) {
		DRM618_REFUSE("the free of coherent memory that is not allocated");
		return;
	}
	bus_dmamap_unload(a->tag, a->map);
	bus_dmamap_destroy(a->tag, a->map);
	bus_dmamem_unmap(a->tag, a->kva, a->size);
	bus_dmamem_free(a->tag, &a->seg, a->rseg);
	kmem_free(a, sizeof(*a));
}
