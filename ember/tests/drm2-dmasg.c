/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Kernel-side checks of the DMA of scatter lists (drm618/drm618_dma.c): a table is
 * mapped through the bus_dma tag of its device and never by assuming that the bus
 * address is the physical one.  The device here is an address with the tags of a
 * PCI device of the guest (a substituted device): addresses and lengths after the
 * mapping, the merge of entries that follow each other in memory, the refusal of
 * memory above the mask of the device, the refusal when the segments of the device
 * run out, the map that the unmap gives back, repeated mapping, the sync calls, and
 * what a table says before it is mapped (an invalid address, no length).
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/pci.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>

#include <drm618_dma.h>
#include <drm618_refused.h>

static int t_run, t_fail;

#define	CHECK(cond)	do {						\
	t_run++;							\
	if (!(cond)) {							\
		t_fail++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);	\
	}								\
} while (0)

static int
t_pci_any(const struct pci_attach_args *pa __unused)
{

	return 1;
}

#define	NP	8

int	drm2_dmasg_run(void);

/* the table: one entry for each of n pages, none merged by the helper */
static int
t_table(struct sg_table *sgt, struct page **pages, unsigned n)
{
	struct scatterlist *sg;
	unsigned i;
	int error;

	error = sg_alloc_table(sgt, n, GFP_KERNEL);
	if (error != 0)
		return error;
	for_each_sgtable_sg(sgt, sg, i)
		sg_set_page(sg, pages[i], PAGE_SIZE, 0);
	return 0;
}

int
drm2_dmasg_run(void)
{
	struct pci_attach_args pa;
	char dvc, nodev;
	struct device *dv = (struct device *)&dvc;	/* a device is only an address here */
	struct device *nd = (struct device *)&nodev;	/* a device without tags */
	struct page *run, *pages[NP], *odd[4];
	struct sg_table t, t2;
	struct scatterlist *sg;
	unsigned i, r0, m0, s0, n;

	t_run = t_fail = 0;
	drm618_refusals_reset();
	memset(&t2, 0, sizeof(t2));
	if (pci_find_device(&pa, t_pci_any) == 0) {
		CHECK(0);
		goto out;
	}

	/* a table that was never mapped says so: an invalid address and no length, on every entry */
	run = alloc_pages(GFP_KERNEL | __GFP_ZERO, 2);		/* 4 pages that follow each other */
	CHECK(run != NULL);
	if (run == NULL)
		goto out;
	for (i = 0; i < 4; i++)
		pages[i] = drm618_nth_page(run, i);
	CHECK(t_table(&t, pages, 4) == 0);
	for_each_sgtable_sg(&t, sg, i) {
		CHECK(sg_dma_address(sg) == DMA_MAPPING_ERROR);
		CHECK(sg_dma_len(sg) == 0);
	}

	/* without a device, or with one that has no tags: refused (-EOPNOTSUPP), said, the table stays unmapped */
	r0 = drm618_refusals();
	CHECK(dma_map_sgtable(NULL, &t, DMA_BIDIRECTIONAL, 0) == -EOPNOTSUPP);
	CHECK(dma_map_sgtable(nd, &t, DMA_BIDIRECTIONAL, 0) == -EOPNOTSUPP);
	CHECK(drm618_refusals() > r0);
	CHECK(sg_dma_address(t.sgl) == DMA_MAPPING_ERROR && sg_dma_len(t.sgl) == 0);
	CHECK(t.nents == t.orig_nents);

	drm618_dma_set_tags(dv, pa.pa_dmat64, pa.pa_dmat);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(39)) == 0);
	CHECK(drm618_dma_maps(dv) == 0);

	/* The firmware image keeps a single streaming DMA allocation. */
	{
		dma_addr_t address = DMA_MAPPING_ERROR;
		uint8_t *image;
		unsigned syncs_before;

		CHECK(dma_alloc_noncoherent(nd, PAGE_SIZE, &address,
		    DMA_TO_DEVICE, GFP_KERNEL) == NULL);
		CHECK(dma_alloc_noncoherent(dv, SIZE_MAX, &address,
		    DMA_TO_DEVICE, GFP_KERNEL) == NULL);
		image = dma_alloc_noncoherent(dv, PAGE_SIZE, &address,
		    DMA_TO_DEVICE, GFP_KERNEL);
		CHECK(image != NULL);
		if (image != NULL) {
			CHECK(address != DMA_MAPPING_ERROR);
			CHECK(address <= DMA_BIT_MASK(32) - (PAGE_SIZE - 1));
			image[0] = 0xa5;
			image[PAGE_SIZE - 1] = 0x5a;
			syncs_before = drm618_dma_syncs(dv);
			dma_sync_single_for_device(dv, address, PAGE_SIZE,
			    DMA_TO_DEVICE);
			CHECK(drm618_dma_syncs(dv) == syncs_before + 1);
			dma_sync_single_for_cpu(dv, address, PAGE_SIZE,
			    DMA_TO_DEVICE);
			CHECK(drm618_dma_syncs(dv) == syncs_before + 2);
			dma_sync_single_for_device(dv, address + PAGE_SIZE - 1, 2,
			    DMA_TO_DEVICE);
			dma_sync_single_for_device(dv, address, PAGE_SIZE,
			    DMA_FROM_DEVICE);
			CHECK(drm618_dma_syncs(dv) == syncs_before + 2);
			dma_free_noncoherent(dv, PAGE_SIZE - 1, image, address,
			    DMA_TO_DEVICE);
			dma_sync_single_for_device(dv, address + PAGE_SIZE - 1, 1,
			    DMA_TO_DEVICE);
			dma_sync_single_for_cpu(dv, address + PAGE_SIZE - 1, 1,
			    DMA_TO_DEVICE);
			CHECK(drm618_dma_syncs(dv) == syncs_before + 4);
			dma_free_noncoherent(dv, PAGE_SIZE, image, address,
			    DMA_TO_DEVICE);
			dma_sync_single_for_device(dv, address, PAGE_SIZE,
			    DMA_TO_DEVICE);
			CHECK(drm618_dma_syncs(dv) == syncs_before + 4);
		}
	}

	/* entries that follow each other in memory are merged by the map: one segment of four pages */
	m0 = drm618_dma_maps(dv);
	CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == 0);
	CHECK(drm618_dma_maps(dv) == m0 + 1);
	CHECK(t.nents == 1);
	CHECK(sg_dma_len(&t.sgl[0]) == 4 * PAGE_SIZE);
	CHECK(sg_dma_address(&t.sgl[0]) == page_to_phys(run));	/* what the tag says; no IOMMU in the guest */
	for (i = 1; i < t.orig_nents; i++)
		CHECK(sg_dma_len(&t.sgl[i]) == 0);
	/* the table is walked by its mapped entries */
	n = 0;
	for_each_sgtable_dma_sg(&t, sg, i)
		n += sg_dma_len(sg);
	CHECK(n == 4 * PAGE_SIZE);
	{
		struct sg_dma_page_iter diter;

		n = 0;
		for_each_sgtable_dma_page(&t, &diter, 0) {
			if (n >= 6)		/* never loop on a broken iterator */
				break;
			CHECK(sg_page_iter_dma_address(&diter) == page_to_phys(run) + (dma_addr_t)n * PAGE_SIZE);
			n++;
		}
		CHECK(n == 4);
	}

	/* sync: through the map, counted; a table that is not mapped is refused, said once */
	s0 = drm618_dma_syncs(dv);
	dma_sync_sgtable_for_device(dv, &t, DMA_TO_DEVICE);
	dma_sync_sgtable_for_cpu(dv, &t, DMA_FROM_DEVICE);
	dma_sync_sg_for_device(dv, t.sgl, t.orig_nents, DMA_BIDIRECTIONAL);
	dma_sync_sg_for_cpu(dv, t.sgl, t.orig_nents, DMA_BIDIRECTIONAL);
	CHECK(drm618_dma_syncs(dv) == s0 + 4);
	r0 = drm618_refusals();
	dma_sync_sgtable_for_cpu(dv, &t2, DMA_FROM_DEVICE);	/* t2 is not a table that was mapped */
	CHECK(drm618_refusals() == r0 + 1);
	dma_sync_sgtable_for_cpu(dv, &t2, DMA_FROM_DEVICE);
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(drm618_dma_syncs(dv) == s0 + 4);

	/* the unmap gives the map back, and the table says unmapped again */
	dma_unmap_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0);
	CHECK(drm618_dma_maps(dv) == m0);
	CHECK(sg_dma_address(&t.sgl[0]) == DMA_MAPPING_ERROR && sg_dma_len(&t.sgl[0]) == 0);
	r0 = drm618_refusals();
	dma_unmap_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0);	/* not mapped (any more): said once */
	CHECK(drm618_refusals() == r0 + 1);
	dma_unmap_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0);
	CHECK(drm618_refusals() == r0 + 1);

	/* repeated mapping: the same table 200 times, the count of maps returns to where it was */
	for (i = 0; i < 200; i++) {
		CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, DMA_ATTR_SKIP_CPU_SYNC) == 0);
		if (sg_dma_address(&t.sgl[0]) != page_to_phys(run) || t.nents != 1) {
			CHECK(0);
			break;
		}
		dma_unmap_sgtable(dv, &t, DMA_BIDIRECTIONAL, DMA_ATTR_SKIP_CPU_SYNC);
	}
	CHECK(drm618_dma_maps(dv) == m0);

	/* the segments of the device run out: one entry of four pages with a limit of one page for a segment */
	sg_free_table(&t);
	CHECK(sg_alloc_table(&t, 1, GFP_KERNEL) == 0);
	sg_set_page(t.sgl, run, 4 * PAGE_SIZE, 0);
	CHECK(dma_set_max_seg_size(dv, PAGE_SIZE) == 0);
	r0 = drm618_refusals();
	CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == -EIO);
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(drm618_dma_maps(dv) == m0);
	CHECK(sg_dma_address(t.sgl) == DMA_MAPPING_ERROR && sg_dma_len(t.sgl) == 0);
	CHECK(dma_map_sg_attrs(dv, t.sgl, 1, DMA_BIDIRECTIONAL, 0) == 0);	/* the same answer for the table of the older call */
	CHECK(dma_set_max_seg_size(dv, UINT_MAX) == 0);
	CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == 0);
	CHECK(t.nents == 1 && sg_dma_len(t.sgl) == 4 * PAGE_SIZE);
	dma_unmap_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0);
	CHECK(drm618_dma_maps(dv) == m0);
	sg_free_table(&t);

	/* entries that do not follow each other are not merged: every page has its own segment and address */
	for (i = 0; i < 4; i++) {
		odd[i] = alloc_page(GFP_KERNEL | __GFP_ZERO);
		CHECK(odd[i] != NULL);
		if (odd[i] == NULL)
			goto freeodd;
	}
	/* two pages from the run, one page between them left out, then the others: the physical order is not the table order */
	pages[0] = odd[0];
	pages[1] = drm618_nth_page(run, 3);
	pages[2] = drm618_nth_page(run, 1);
	pages[3] = odd[1];
	CHECK(t_table(&t, pages, 4) == 0);
	CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == 0);
	CHECK(t.nents >= 3 && t.nents <= 4);
	n = 0;
	for (i = 0, sg = t.sgl; i < t.nents; i++, sg = sg_next(sg)) {
		CHECK(sg_dma_len(sg) >= PAGE_SIZE);
		n += sg_dma_len(sg);
	}
	CHECK(n == 4 * PAGE_SIZE);
	CHECK(sg_dma_address(&t.sgl[1]) == page_to_phys(drm618_nth_page(run, 3)));
	CHECK(sg_dma_address(&t.sgl[2]) == page_to_phys(drm618_nth_page(run, 1)) || t.nents == 3);
	dma_unmap_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0);
	sg_free_table(&t);

	/* memory above the mask is not mapped: refused (-EIO), said once, nothing is left mapped */
	CHECK(t_table(&t, pages, 4) == 0);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(12)) == 0);
	r0 = drm618_refusals();
	CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == -EIO);
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == -EIO);
	CHECK(drm618_refusals() == r0 + 1);
	CHECK(drm618_dma_maps(dv) == m0);
	CHECK(sg_dma_address(t.sgl) == DMA_MAPPING_ERROR && sg_dma_len(t.sgl) == 0);
	CHECK(t.nents == t.orig_nents);
	CHECK(dma_set_mask(dv, DMA_BIT_MASK(39)) == 0);
	sg_free_table(&t);

freeodd:
	for (i = 0; i < 4; i++)
		if (odd[i] != NULL)
			__free_page(odd[i]);
	__free_pages(run, 2);

	/* the end of the device takes back what a caller forgot: a map is left, the device is released with a line */
	{
		struct page *p1 = alloc_page(GFP_KERNEL | __GFP_ZERO);

		CHECK(p1 != NULL);
		if (p1 != NULL) {
			pages[0] = p1;
			CHECK(t_table(&t, pages, 1) == 0);
			CHECK(dma_map_sgtable(dv, &t, DMA_BIDIRECTIONAL, 0) == 0);
			CHECK(drm618_dma_maps(dv) == m0 + 1);
			drm618_dma_release(dv);
			CHECK(drm618_dma_maps(dv) == 0);
			sg_free_table(&t);
			__free_page(p1);
		}
	}
out:
	if (t_fail != 0)
		printf("drm2-dmasg: %d of %d checks FAILED\n", t_fail, t_run);
	else
		printf("drm2-dmasg: %d checks, 0 failed\n", t_run);
	return t_fail;
}
