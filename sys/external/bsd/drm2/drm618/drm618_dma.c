/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915 (i915_driver.c i915_set_dma_info,
 * i915_gem_gtt.c, gem/i915_gem_phys.c) and what they do with the results, bus_dma(9) and the 5.6 port's
 * pci/drm_pci.c for the use of the tags (BSD). Noncoherent allocation
 * follows the Linux 6.18 DMA API and uses bus_dma for the operations.
 *
 * DMA of the devices of the 6.18 layer through bus_dma (drm618_dma.h): the address that the device uses is the one
 * that bus_dma gives, never the physical address assumed to be it.
 *
 *   - dma_set_mask and dma_set_coherent_mask record the mask; a mask that the tags of the device cannot reach (a
 *     64 bit one with a 32 bit tag only), an empty one, or a device without tags is -EIO and said once.
 *   - dma_map_sgtable and dma_map_sg_attrs map a table whose entries are pages: one bus_dma map, loaded
 *     from the physical segments of the entries (bus_dmamap_load_raw); the entries that follow each other
 *     in memory are merged (up to the segment size of the device, dma_set_max_seg_size, not set: no limit).
 *     The result goes into the first entries (sg_dma_address and sg_dma_len; the entries that follow have no
 *     length and the invalid address, as Linux leaves them when it merges) and the number of them is the
 *     result (dma_map_sg_attrs) or nents of the table (dma_map_sgtable).  Refused, said once, and the table
 *     stays as it was: a device without tags (-EOPNOTSUPP), an entry without a page or empty (-EINVAL), an
 *     entry above the mask (bus_dma would bounce it, and nothing here copies a bounce buffer back), a table
 *     that needs more segments than it has entries (the entries are longer than the segment size, or the
 *     map cannot hold them), a table that is mapped already (-EIO).  Unless DMA_ATTR_SKIP_CPU_SYNC is
 *     given the map hands the table to the device (bus_dmamap_sync, as the direction says) and the unmap
 *     back to the CPU.  The unmap gives the map back and puts the table in the state of one that was never
 *     mapped (the invalid address, no length); a table that is not mapped is said once.  dma_sync_sg_* and
 *     dma_sync_sgtable_* are bus_dmamap_sync on the map of the table.
 *   - dma_alloc_coherent allocates zeroed memory (bus_dmamem_alloc on the 32 bit tag for a mask of 32 bits or less, which
 *     bounds the memory; the address is checked against the mask) below the coherent mask, maps it into the
 *     kernel (coherent) and loads a map for its bus address; NULL, said once, when there is no such memory.
 *     dma_free_coherent gives it back.
 *   - dma_alloc_noncoherent also uses the coherent address mask, as
 *     dma_alloc_pages does. Its ordinary CPU mapping needs explicit sync.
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
#include <linux/gfp.h>
#include <linux/mutex.h>
#include <linux/scatterlist.h>
#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

DEFINE_MUTEX(drm618_dma_lock);

struct dma_map {
	LIST_ENTRY(dma_map)	link;
	struct scatterlist	*sgl;
	int			norig;		/* the entries of the table, to put them back to unmapped */
	bus_dmamap_t		map;
	bus_dma_tag_t		tag;
};

struct dma_alloc {
	LIST_ENTRY(dma_alloc)	link;
	void			*kva;
	size_t			len;
	size_t			size;
	enum dma_data_direction	dir;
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
	bus_size_t		maxseg;		/* the segment size of a mapping */
	unsigned		nsyncs;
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
		dd->maxseg = (bus_size_t)-1;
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
dma_destroy_alloc(struct dma_alloc *a)
{

	bus_dmamap_unload(a->tag, a->map);
	bus_dmamap_destroy(a->tag, a->map);
	bus_dmamem_unmap(a->tag, a->kva, a->size);
	bus_dmamem_free(a->tag, &a->seg, a->rseg);
	kmem_free(a, sizeof(*a));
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
		printf("drm618: DMA memory is left at the end of the device, freed\n");
		LIST_REMOVE(a, link);
		dma_destroy_alloc(a);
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
dd_get(struct device *dev, bus_dma_tag_t *tagp, uint64_t *maskp, uint64_t *cmaskp, bus_size_t *maxsegp)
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
		if (maxsegp != NULL)
			*maxsegp = dd->maxseg;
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

/* the operations of bus_dmamap_sync that a direction asks for: to the device before, to the CPU after */
static int
dma_sync_ops(int dir, bool tocpu)
{
	int ops = 0;

	if (dir == DMA_TO_DEVICE || dir == DMA_BIDIRECTIONAL)
		ops |= tocpu ? BUS_DMASYNC_POSTWRITE : BUS_DMASYNC_PREWRITE;
	if (dir == DMA_FROM_DEVICE || dir == DMA_BIDIRECTIONAL)
		ops |= tocpu ? BUS_DMASYNC_POSTREAD : BUS_DMASYNC_PREREAD;
	return ops;
}

static void
dma_do_sync(struct dma_dev *dd, struct dma_map *m, int dir, bool tocpu)
{
	int ops = dma_sync_ops(dir, tocpu);

	if (ops == 0)
		return;
	if (dd != NULL)
		dd->nsyncs++;	/* with the lock held */
	bus_dmamap_sync(m->tag, m->map, 0, m->map->dm_mapsize, ops);
}

/* the map of a table of the device, with the lock held */
static struct dma_map *
map_find(struct dma_dev *dd, struct scatterlist *sgl)
{
	struct dma_map *m;

	LIST_FOREACH(m, &dd->maps, link)
		if (m->sgl == sgl)
			return m;
	return NULL;
}

/*
 * The mapping of a table: 0 and the entries that carry a bus address in *countp, or a negative errno
 * (the refusals in the comment at the top).
 */
static int
dma_map_table(struct device *dev, struct scatterlist *sgl, int nents, int dir, unsigned long attrs,
    int *countp)
{
	bus_dma_tag_t tag;
	uint64_t mask;
	bus_size_t maxseg;
	bus_dma_segment_t *segs;
	bus_dmamap_t map;
	struct scatterlist *sg;
	struct dma_dev *dd;
	struct dma_map *m;
	bus_size_t total = 0;
	int i, error, ret;
	bool loaded = false;

	if (nents <= 0 || sgl == NULL)
		return -EINVAL;
	if (!dd_get(dev, &tag, &mask, NULL, &maxseg)) {
		DRM618_REFUSE("the device has no DMA tag");
		return -EOPNOTSUPP;
	}
	segs = kmem_zalloc(nents * sizeof(*segs), KM_SLEEP);
	for (i = 0, sg = sgl; i < nents && sg != NULL; i++, sg = sg_next(sg)) {
		paddr_t pa;

		if (sg_page(sg) == NULL) {
			DRM618_REFUSE("a table entry without a page is not mapped");
			ret = -EINVAL;
			goto fail;
		}
		pa = sg_phys(sg);
		if (sg->length == 0) {
			DRM618_REFUSE("an empty table entry is not mapped");
			ret = -EINVAL;
			goto fail;
		}
		if ((uint64_t)pa + sg->length - 1 > mask) {
			DRM618_REFUSE("a table entry above the DMA mask is not mapped");
			ret = -EIO;
			goto fail;
		}
		segs[i].ds_addr = pa;
		segs[i].ds_len = sg->length;
		total += sg->length;
	}
	if (i != nents) {
		DRM618_REFUSE("a table that is shorter than its count");
		ret = -EINVAL;
		goto fail;
	}
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd == NULL || map_find(dd, sgl) != NULL) {
		mutex_unlock(&drm618_dma_lock);
		DRM618_REFUSE("the table is mapped already, or the device went");
		ret = -EIO;
		goto fail;
	}
	mutex_unlock(&drm618_dma_lock);
	/* the segment size of the device bounds a segment, and so the merge of entries */
	maxseg = MIN(maxseg, UINT_MAX);		/* sg_dma_len is an unsigned int */
	/*
	 * The 32 bit tag of x86 takes a bounce buffer at the creation; with
	 * fewer segments than pages it has to be contiguous below 4 GiB.
	 */
	error = bus_dmamap_create(tag, total, MAX(nents, howmany(total, PAGE_SIZE)),
	    MIN(total, maxseg), 0, BUS_DMA_WAITOK, &map);
	if (error != 0) {
		DRM618_REFUSE("no DMA map for the table");
		ret = -ENOMEM;
		goto fail;
	}
	error = bus_dmamap_load_raw(tag, map, segs, nents, total, BUS_DMA_WAITOK);
	loaded = (error == 0);
	/* bus_dma merges up to the segment size but does not cut an entry that is longer: that is a segment too many */
	for (i = 0; error == 0 && i < map->dm_nsegs; i++)
		if (map->dm_segs[i].ds_len > maxseg)
			error = EFBIG;
	if (error != 0 || map->dm_nsegs > nents) {
		if (loaded)
			bus_dmamap_unload(tag, map);	/* only a map that was loaded */
		bus_dmamap_destroy(tag, map);
		DRM618_REFUSE("the table needs more DMA segments than it has entries (the segment size of the device), or the map could not be loaded");
		ret = -EIO;
		goto fail;
	}
	m = kmem_zalloc(sizeof(*m), KM_SLEEP);
	m->sgl = sgl;
	m->norig = nents;
	m->map = map;
	m->tag = tag;
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd == NULL || map_find(dd, sgl) != NULL) {
		mutex_unlock(&drm618_dma_lock);
		bus_dmamap_unload(tag, map);
		bus_dmamap_destroy(tag, map);
		kmem_free(m, sizeof(*m));
		DRM618_REFUSE("the table is mapped already, or the device went");
		ret = -EIO;
		goto fail;
	}
	LIST_INSERT_HEAD(&dd->maps, m, link);
	if ((attrs & DMA_ATTR_SKIP_CPU_SYNC) == 0)
		dma_do_sync(dd, m, dir, false);
	mutex_unlock(&drm618_dma_lock);
	for (i = 0, sg = sgl; i < nents; i++, sg = sg_next(sg)) {
		if (i < map->dm_nsegs) {
			sg_dma_address(sg) = map->dm_segs[i].ds_addr;
			sg_dma_len(sg) = map->dm_segs[i].ds_len;
		} else {
			sg_dma_address(sg) = DMA_MAPPING_ERROR;
			sg_dma_len(sg) = 0;
		}
	}
	*countp = map->dm_nsegs;
	kmem_free(segs, nents * sizeof(*segs));
	return 0;
fail:
	kmem_free(segs, nents * sizeof(*segs));
	return ret;
}

static void
dma_unmap_table(struct device *dev, struct scatterlist *sgl, int dir, unsigned long attrs)
{
	struct dma_dev *dd;
	struct dma_map *m = NULL;
	struct scatterlist *sg;
	int i;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		m = map_find(dd, sgl);
		if (m != NULL) {
			LIST_REMOVE(m, link);
			if ((attrs & DMA_ATTR_SKIP_CPU_SYNC) == 0)
				dma_do_sync(dd, m, dir, true);
		}
	}
	mutex_unlock(&drm618_dma_lock);
	if (m == NULL) {
		DRM618_REFUSE("the unmap of a table that is not mapped");
		return;
	}
	bus_dmamap_unload(m->tag, m->map);
	bus_dmamap_destroy(m->tag, m->map);
	/* the table is as if it never was mapped: nothing that looks like a bus address stays in it */
	for (i = 0, sg = sgl; i < m->norig && sg != NULL; i++, sg = sg_next(sg)) {
		sg_dma_address(sg) = DMA_MAPPING_ERROR;
		sg_dma_len(sg) = 0;
	}
	kmem_free(m, sizeof(*m));
}

static void
dma_sync_table(struct device *dev, struct scatterlist *sgl, int dir, bool tocpu)
{
	struct dma_dev *dd;
	struct dma_map *m = NULL;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		m = map_find(dd, sgl);
		if (m != NULL)
			dma_do_sync(dd, m, dir, tocpu);
	}
	mutex_unlock(&drm618_dma_lock);
	if (m == NULL)
		DRM618_REFUSE("the sync of a table that is not mapped");
}

int
dma_map_sg_attrs(struct device *dev, struct scatterlist *sgl, int nents, int dir, unsigned long attrs)
{
	int count = 0;

	if (dma_map_table(dev, sgl, nents, dir, attrs, &count) != 0)
		return 0;
	return count;
}

void
dma_unmap_sg(struct device *dev, struct scatterlist *sgl, int nents __unused, int dir)
{

	dma_unmap_table(dev, sgl, dir, 0);
}

int
dma_map_sgtable(struct device *dev, struct sg_table *sgt, enum dma_data_direction dir,
    unsigned long attrs)
{
	int count = 0, error;

	error = dma_map_table(dev, sgt->sgl, sgt->orig_nents, dir, attrs, &count);
	if (error != 0)
		return error;
	sgt->nents = count;
	return 0;
}

void
dma_unmap_sgtable(struct device *dev, struct sg_table *sgt, enum dma_data_direction dir,
    unsigned long attrs)
{

	dma_unmap_table(dev, sgt->sgl, dir, attrs);
}

void
dma_sync_sg_for_cpu(struct device *dev, struct scatterlist *sgl, int nents __unused,
    enum dma_data_direction dir)
{

	dma_sync_table(dev, sgl, dir, true);
}

void
dma_sync_sg_for_device(struct device *dev, struct scatterlist *sgl, int nents __unused,
    enum dma_data_direction dir)
{

	dma_sync_table(dev, sgl, dir, false);
}

void
dma_sync_sgtable_for_cpu(struct device *dev, struct sg_table *sgt, enum dma_data_direction dir)
{

	dma_sync_table(dev, sgt->sgl, dir, true);
}

void
dma_sync_sgtable_for_device(struct device *dev, struct sg_table *sgt, enum dma_data_direction dir)
{

	dma_sync_table(dev, sgt->sgl, dir, false);
}

int
dma_set_max_seg_size(struct device *dev, unsigned int size)
{
	struct dma_dev *dd;
	int ret = -EIO;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL && size != 0) {
		dd->maxseg = size;
		ret = 0;
	}
	mutex_unlock(&drm618_dma_lock);
	if (ret != 0)
		DRM618_REFUSE("no segment size: the device has no DMA record, or the size is 0");
	return ret;
}

unsigned
drm618_dma_maps(struct device *dev)
{
	struct dma_dev *dd;
	struct dma_map *m;
	unsigned n = 0;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL)
		LIST_FOREACH(m, &dd->maps, link)
			n++;
	mutex_unlock(&drm618_dma_lock);
	return n;
}

unsigned
drm618_dma_syncs(struct device *dev)
{
	struct dma_dev *dd;
	unsigned n = 0;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL)
		n = dd->nsyncs;
	mutex_unlock(&drm618_dma_lock);
	return n;
}

static bus_dma_tag_t
dma_alloc_tag(struct dma_dev *dd, uint64_t mask)
{

	if (dd->t32 != NULL && (mask <= DMA_BIT_MASK(32) || dd->t64 == NULL))
		return dd->t32;
	return dd->t64;
}

int
drm618_dma_streaming(struct device *dev, bus_dma_tag_t *tag, uint64_t *mask)
{
	struct dma_dev *dd;
	int error = ENOENT;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		*mask = dd->mask;
		*tag = dma_alloc_tag(dd, *mask);
		error = *tag == NULL ? EIO : 0;
	}
	mutex_unlock(&drm618_dma_lock);
	return error;
}

/* The same for memory that follows the coherent mask. */
int
drm618_dma_coherent(struct device *dev, bus_dma_tag_t *tag, uint64_t *mask)
{
	struct dma_dev *dd;
	int error = ENOENT;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		*mask = dd->cmask;
		*tag = dma_alloc_tag(dd, *mask);
		error = *tag == NULL ? EIO : 0;
	}
	mutex_unlock(&drm618_dma_lock);
	return error;
}

static bool
dma_address_fits(uint64_t address, size_t size, uint64_t mask)
{

	return address <= mask && size - 1 <= mask - address;
}

static void *
dma_alloc_one(struct device *dev, size_t len, dma_addr_t *handle,
    enum dma_data_direction dir)
{
	bus_dma_tag_t tag = NULL;
	uint64_t mask = 0;
	struct dma_alloc *a;
	struct dma_dev *dd;
	void *kva;
	size_t size;
	const bool coherent = dir == DMA_NONE;
	int error;

	if (len == 0 || len > SIZE_MAX - (PAGE_SIZE - 1)) {
		DRM618_REFUSE("invalid DMA allocation size");
		return NULL;
	}
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		mask = dd->cmask;
		tag = dma_alloc_tag(dd, mask);
	}
	mutex_unlock(&drm618_dma_lock);
	if (tag == NULL) {
		DRM618_REFUSE("no DMA tag for the device");
		return NULL;
	}

	size = roundup2(len, PAGE_SIZE);
	a = kmem_zalloc(sizeof(*a), KM_SLEEP);
	a->len = len;
	a->size = size;
	a->dir = dir;
	a->tag = tag;
	error = bus_dmamem_alloc(tag, size, PAGE_SIZE, 0, &a->seg, 1, &a->rseg, BUS_DMA_WAITOK);
	if (error != 0) {
		DRM618_REFUSE("no memory for DMA");
		goto fail0;
	}
	if (coherent && !dma_address_fits(a->seg.ds_addr, size, mask)) {
		DRM618_REFUSE("no memory below the coherent DMA mask");
		goto fail1;
	}
	error = bus_dmamem_map(tag, &a->seg, a->rseg, size, &kva,
	    BUS_DMA_WAITOK | (coherent ? BUS_DMA_COHERENT : 0));
	if (error != 0) {
		DRM618_REFUSE("DMA memory could not be mapped");
		goto fail1;
	}
	memset(kva, 0, size);
	/* a segment per page, for the bounce buffer (see dma_map_table) */
	error = bus_dmamap_create(tag, size, atop(size), size, 0, BUS_DMA_WAITOK,
	    &a->map);
	if (error != 0) {
		DRM618_REFUSE("no DMA map for the allocation");
		goto fail2;
	}
	error = bus_dmamap_load(tag, a->map, kva, size, NULL, BUS_DMA_WAITOK);
	if (error != 0 || a->map->dm_nsegs != 1 ||
	    !dma_address_fits(a->map->dm_segs[0].ds_addr, size, mask)) {
		if (error == 0)
			bus_dmamap_unload(tag, a->map);
		DRM618_REFUSE("the DMA allocation could not be loaded below the mask");
		goto fail3;
	}
	a->kva = kva;
	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd == NULL || dd->cmask != mask || dma_alloc_tag(dd, mask) != tag) {
		mutex_unlock(&drm618_dma_lock);
		bus_dmamap_unload(tag, a->map);
		goto fail3;
	}
	LIST_INSERT_HEAD(&dd->allocs, a, link);
	if (handle != NULL)
		*handle = a->map->dm_segs[0].ds_addr;
	mutex_unlock(&drm618_dma_lock);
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

static void
dma_free_one(struct device *dev, size_t size, void *cpu_addr,
    dma_addr_t handle, enum dma_data_direction dir)
{
	struct dma_dev *dd;
	struct dma_alloc *a = NULL;

	mutex_lock(&drm618_dma_lock);
	dd = dd_find(dev);
	if (dd != NULL) {
		LIST_FOREACH(a, &dd->allocs, link)
			if (a->kva == cpu_addr && a->dir == dir &&
			    (dir == DMA_NONE || (size == a->len &&
			    handle == a->map->dm_segs[0].ds_addr)))
				break;
		if (a != NULL)
			LIST_REMOVE(a, link);
	}
	mutex_unlock(&drm618_dma_lock);
	if (a == NULL) {
		DRM618_REFUSE("the DMA free does not match an allocation");
		return;
	}
	dma_destroy_alloc(a);
}

void *
dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *handle,
    gfp_t gfp __unused)
{

	return dma_alloc_one(dev, size, handle, DMA_NONE);
}

void
dma_free_coherent(struct device *dev, size_t size, void *cpu_addr,
    dma_addr_t handle)
{

	dma_free_one(dev, size, cpu_addr, handle, DMA_NONE);
}

void *
dma_alloc_noncoherent(struct device *dev, size_t size, dma_addr_t *handle,
    enum dma_data_direction dir, gfp_t gfp)
{

	if (dma_sync_ops(dir, false) == 0 || handle == NULL ||
	    !gfpflags_allow_blocking(gfp)) {
		DRM618_REFUSE("invalid direction, handle or allocation flags for noncoherent DMA");
		return NULL;
	}
	return dma_alloc_one(dev, size, handle, dir);
}

void
dma_free_noncoherent(struct device *dev, size_t size, void *cpu_addr,
    dma_addr_t handle, enum dma_data_direction dir)
{

	if (dma_sync_ops(dir, false) == 0) {
		DRM618_REFUSE("invalid direction for a noncoherent DMA free");
		return;
	}
	dma_free_one(dev, size, cpu_addr, handle, dir);
}

static void
dma_sync_one(struct device *dev, dma_addr_t handle, size_t size,
    enum dma_data_direction dir, bool tocpu)
{
	struct dma_dev *dd;
	struct dma_alloc *a;
	const int ops = dma_sync_ops(dir, tocpu);

	if (ops != 0 && size != 0) {
		mutex_lock(&drm618_dma_lock);
		dd = dd_find(dev);
		if (dd != NULL) {
			LIST_FOREACH(a, &dd->allocs, link) {
				dma_addr_t base = a->map->dm_segs[0].ds_addr;
				dma_addr_t offset = handle - base;

				if (a->dir != dir || handle < base ||
				    offset >= a->len || size > a->len - offset)
					continue;
				bus_dmamap_sync(a->tag, a->map, offset, size, ops);
				dd->nsyncs++;
				mutex_unlock(&drm618_dma_lock);
				return;
			}
		}
		mutex_unlock(&drm618_dma_lock);
	}
	DRM618_REFUSE("the DMA sync does not match an allocation");
}

void
dma_sync_single_for_device(struct device *dev, dma_addr_t handle, size_t size,
    enum dma_data_direction dir)
{

	dma_sync_one(dev, handle, size, dir, false);
}

void
dma_sync_single_for_cpu(struct device *dev, dma_addr_t handle, size_t size,
    enum dma_data_direction dir)
{

	dma_sync_one(dev, handle, size, dir, true);
}
