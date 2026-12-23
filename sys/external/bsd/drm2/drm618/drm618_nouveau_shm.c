/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.
 *
 * Memory for the message queues between the CPU and GSP.  GSP reads them
 * through a page table with one entry per page, so the pages need not be
 * contiguous (NVIDIA's open driver allocates them NV_MEMORY_NONCONTIGUOUS).
 * dma_alloc_coherent() takes one segment: 129 pages below 4 GiB that a
 * machine which ran for a while may not have.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/systm.h>

#include <drm618_dma.h>
#include <drm618_nouveau_shm.h>

struct shm {
	LIST_ENTRY(shm)		link;
	void			*kva;
	size_t			size;
	bus_dma_tag_t		tag;
	bus_dmamap_t		map;
	bus_dma_segment_t	*segs;
	int			rsegs, npages;
};

static LIST_HEAD(, shm) shms = LIST_HEAD_INITIALIZER(shms);
static kmutex_t shm_lock;

void
drm618_nouveau_shm_init(void)
{

	mutex_init(&shm_lock, MUTEX_DEFAULT, IPL_NONE);
}

void
drm618_nouveau_shm_fini(void)
{

	KASSERT(LIST_EMPTY(&shms));
	mutex_destroy(&shm_lock);
}

/*
 * This file is built with the Linux headers, where PAGE_MASK is ~(PAGE_SIZE - 1):
 * use an explicit page offset mask.
 */
#define	SHM_PAGE_OFFSET	((size_t)PAGE_SIZE - 1)

/* one bus address per page of the loaded map; false if a page does not fit */
static bool
shm_page_addresses(const struct shm *s, uint64_t mask, dma_addr_t *pages)
{
	int i, n = 0;

	for (i = 0; i < s->map->dm_nsegs; i++) {
		const bus_addr_t addr = s->map->dm_segs[i].ds_addr;
		const bus_size_t len = s->map->dm_segs[i].ds_len;
		bus_size_t off;

		if (((addr | len) & SHM_PAGE_OFFSET) != 0)
			return false;
		for (off = 0; off < len; off += PAGE_SIZE) {
			if (n >= s->npages || addr + off > mask - SHM_PAGE_OFFSET)
				return false;
			pages[n++] = addr + off;
		}
	}
	return n == s->npages;
}

void *
drm618_nouveau_shm_alloc(struct device *dev, size_t size, dma_addr_t *pages)
{
	bus_dma_tag_t tag;
	uint64_t mask;
	struct shm *s;

	if (size == 0 || (size & SHM_PAGE_OFFSET) != 0 ||
	    drm618_dma_streaming(dev, &tag, &mask) != 0)
		return NULL;

	s = kmem_zalloc(sizeof(*s), KM_SLEEP);
	s->tag = tag;
	s->size = size;
	s->npages = size >> PAGE_SHIFT;
	s->segs = kmem_zalloc(s->npages * sizeof(*s->segs), KM_SLEEP);
	if (bus_dmamem_alloc(tag, size, PAGE_SIZE, 0, s->segs, s->npages,
	    &s->rsegs, BUS_DMA_WAITOK) != 0)
		goto fail0;
	if (bus_dmamem_map(tag, s->segs, s->rsegs, size, &s->kva,
	    BUS_DMA_WAITOK | BUS_DMA_COHERENT) != 0)
		goto fail1;
	memset(s->kva, 0, size);
	/* A segment per page: a bounce buffer of the tag need not be contiguous. */
	if (bus_dmamap_create(tag, size, s->npages, size, 0, BUS_DMA_WAITOK,
	    &s->map) != 0)
		goto fail2;
	if (bus_dmamap_load(tag, s->map, s->kva, size, NULL,
	    BUS_DMA_WAITOK) != 0)
		goto fail3;
	if (!shm_page_addresses(s, mask, pages))
		goto fail4;

	mutex_enter(&shm_lock);
	LIST_INSERT_HEAD(&shms, s, link);
	mutex_exit(&shm_lock);
	return s->kva;

fail4:
	bus_dmamap_unload(tag, s->map);
fail3:
	bus_dmamap_destroy(tag, s->map);
fail2:
	bus_dmamem_unmap(tag, s->kva, size);
fail1:
	bus_dmamem_free(tag, s->segs, s->rsegs);
fail0:
	printf("drm618: no memory for the GSP queues (%zu bytes)\n", size);
	kmem_free(s->segs, s->npages * sizeof(*s->segs));
	kmem_free(s, sizeof(*s));
	return NULL;
}

void
drm618_nouveau_shm_free(void *kva)
{
	struct shm *s;

	mutex_enter(&shm_lock);
	LIST_FOREACH(s, &shms, link)
		if (s->kva == kva)
			break;
	if (s != NULL)
		LIST_REMOVE(s, link);
	mutex_exit(&shm_lock);
	if (s == NULL) {
		printf("drm618: the freed GSP queues were not allocated\n");
		return;
	}
	bus_dmamap_unload(s->tag, s->map);
	bus_dmamap_destroy(s->tag, s->map);
	bus_dmamem_unmap(s->tag, s->kva, s->size);
	bus_dmamem_free(s->tag, s->segs, s->rsegs);
	kmem_free(s->segs, s->npages * sizeof(*s->segs));
	kmem_free(s, sizeof(*s));
}
