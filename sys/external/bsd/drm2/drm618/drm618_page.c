/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Pages and mappings of the
 * 6.18 core as TTM uses them (drm618_page.h): temporary mappings with a cache
 * attribute, ioremap with a record of the ranges, the pages of a shmem file.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/kmem.h>
#include <sys/lockdebug.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/systm.h>

#include <uvm/uvm_extern.h>

#include <drm618_statics.h>
#include <linux/io-mapping.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/scatterlist.h>
#include <linux/spinlock.h>

/*
 * The direct map.  x86 advertises it to the kernel (__HAVE_DIRECT_MAP, set by
 * _KERNEL_OPT) but not to modules, so the macro is not there: the base is the
 * kernel variable.
 */
#if defined(__x86_64__)
extern vaddr_t pmap_direct_base;
#define	DRM618_PA_TO_KVA(pa)	((vaddr_t)pmap_direct_base + (pa))
#elif defined(__aarch64__)
#define	DRM618_PA_TO_KVA(pa)	AARCH64_PA_TO_KVA(pa)
#else
#error "no direct map known for this architecture"
#endif

/*
 * Not trunc_page/round_page: the layer defines PAGE_MASK the way Linux does
 * (the mask of the page address), which turns the NetBSD macros inside out.
 */
#define	DRM618_TRUNC(x)	((x) & ~((__typeof__(x))PAGE_SIZE - 1))
#define	DRM618_ROUND(x)	(((x) + PAGE_SIZE - 1) & ~((__typeof__(x))PAGE_SIZE - 1))

const struct drm618_cpuinfo drm618_boot_cpu_data = { .x86 = 6, .x86_clflush_size = 64 };

/* ---- the direct map ----------------------------------------------------------- */

void *
page_address(struct page *page)
{

	return (void *)DRM618_PA_TO_KVA(VM_PAGE_TO_PHYS(&page->p_vmp));
}

void
clear_highpage(struct page *page)
{

	clear_page(page_address(page));
}

void
copy_highpage(struct page *to, struct page *from)
{

	memcpy(page_address(to), page_address(from), PAGE_SIZE);
}

/* ---- the pages of a shmem file ------------------------------------------- */

void
put_page(struct page *page)
{
	struct vm_page *pg = &page->p_vmp;
	struct uvm_object *uobj = pg->uobject;

	if (uobj != NULL)
		uvm_obj_unwirepages(uobj, pg->offset, pg->offset + PAGE_SIZE);
}

struct page *
shmem_read_mapping_page_gfp(struct address_space *mapping, unsigned long index,
    gfp_t gfp)
{
	struct folio *folio = shmem_read_folio_gfp(mapping, index, gfp);

	if (IS_ERR(folio))
		return ERR_CAST(folio);
	return &folio->page;
}

/* ---- a temporary mapping with the cache attribute of prot ------------------ */

static bool
in_kernel_map(const void *addr)
{
	vaddr_t va = (vaddr_t)addr;

	return va >= vm_map_min(kernel_map) && va < vm_map_max(kernel_map);
}

void *
kmap_local_page_prot(struct page *page, pgprot_t prot)
{
	vaddr_t va;

	/* No attribute besides the protection: the direct map is the mapping. */
	if ((prot & ~(pgprot_t)UVM_PROT_ALL) == 0)
		return page_address(page);

	va = uvm_km_alloc(kernel_map, PAGE_SIZE, 0, UVM_KMF_VAONLY | UVM_KMF_WAITVA);
	pmap_kenter_pa(va, VM_PAGE_TO_PHYS(&page->p_vmp), prot & UVM_PROT_ALL, prot);
	pmap_update(pmap_kernel());
	return (void *)va;
}

void
kunmap_local(const void *addr)
{
	vaddr_t va = DRM618_TRUNC((vaddr_t)addr);

	if (!in_kernel_map(addr))
		return;		/* the direct map: nothing was entered */
	pmap_kremove(va, PAGE_SIZE);
	pmap_update(pmap_kernel());
	uvm_km_free(kernel_map, va, PAGE_SIZE, UVM_KMF_VAONLY);
}

/* ---- physical ranges ------------------------------------------------------- */

struct io_range {
	LIST_ENTRY(io_range)	link;
	vaddr_t			va;
	vsize_t			size;
};

DEFINE_MUTEX(drm618_io_lock);
static LIST_HEAD(, io_range) io_ranges = LIST_HEAD_INITIALIZER(io_ranges);

void *
drm618_ioremap(paddr_t pa, size_t size, int cache)
{
	paddr_t base = DRM618_TRUNC(pa);
	vsize_t off = pa - base;
	vsize_t len = DRM618_ROUND(off + size);
	struct io_range *r;
	vaddr_t va;
	vsize_t i;

	r = kmem_alloc(sizeof(*r), KM_SLEEP);
	va = uvm_km_alloc(kernel_map, len, 0, UVM_KMF_VAONLY | UVM_KMF_NOWAIT);
	if (va == 0) {
		kmem_free(r, sizeof(*r));
		return NULL;
	}
	for (i = 0; i < len; i += PAGE_SIZE)
		pmap_kenter_pa(va + i, base + i, VM_PROT_READ | VM_PROT_WRITE, cache);
	pmap_update(pmap_kernel());
	r->va = va;
	r->size = len;
	mutex_lock(&drm618_io_lock);
	LIST_INSERT_HEAD(&io_ranges, r, link);
	mutex_unlock(&drm618_io_lock);
	return (void *)(va + off);
}

void
drm618_iounmap(void *addr)
{
	vaddr_t va = DRM618_TRUNC((vaddr_t)addr);
	struct io_range *r;

	mutex_lock(&drm618_io_lock);
	LIST_FOREACH(r, &io_ranges, link) {
		if (r->va == va)
			break;
	}
	if (r != NULL)
		LIST_REMOVE(r, link);
	mutex_unlock(&drm618_io_lock);
	if (r == NULL) {
		printf("drm618: iounmap of %p, not an ioremap\n", addr);
		return;
	}
	pmap_kremove(r->va, r->size);
	pmap_update(pmap_kernel());
	uvm_km_free(kernel_map, r->va, r->size, UVM_KMF_VAONLY);
	kmem_free(r, sizeof(*r));
}

/* ---- physical pages: a bounded wait ------------------------------------------ */

/*
 * uvm_pglistalloc() with waitok does not come back while the pages of the range
 * are all taken and the system has free memory above it: uvm_wait() returns at
 * once, the thread spins in the kernel and no signal reaches it.  So the call
 * here never waits.  With retry it sleeps between the calls, a signal ends the
 * sleep (EINTR), and after DRM618_PGALLOC_TRIES calls the answer is ENOMEM.
 */
#define	DRM618_PGALLOC_TRIES	200
#define	DRM618_PGALLOC_MS	10
#define	DRM618_PGALLOC_CHUNK	((psize_t)2 << 20)

int
drm618_pglistalloc(psize_t size, paddr_t high, paddr_t alignment,
    struct pglist *pgl, int nsegs, bool retry)
{
	static struct timeval said;
	static const struct timeval interval = { 10, 0 };
	/* Pages that need not be contiguous come in pieces, that are kept. */
	const bool split = alignment <= PAGE_SIZE &&
	    (psize_t)nsegs >= size >> PAGE_SHIFT;
	const unsigned int limit = retry ? DRM618_PGALLOC_TRIES : 1;
	unsigned int tries = limit;
	psize_t chunk = split ? DRM618_PGALLOC_CHUNK : size, done = 0;
	struct pglist part;
	int error = 0;

	TAILQ_INIT(pgl);
	while (done < size) {
		const psize_t want = MIN(chunk, size - done);

		TAILQ_INIT(&part);
		error = uvm_pglistalloc(want, 0, high, alignment, 0, &part,
		    split ? (int)(want >> PAGE_SHIFT) : nsegs, 0);
		if (error == 0) {
			TAILQ_CONCAT(pgl, &part, pageq.queue);
			done += want;
			tries = limit;
			if (split)
				chunk = MIN(chunk * 2, DRM618_PGALLOC_CHUNK);
			continue;
		}
		if (error != ENOMEM)
			break;
		if (split && want > PAGE_SIZE) {
			/* round_page() is wrong under the Linux PAGE_MASK. */
			chunk = (want >> (PAGE_SHIFT + 1)) << PAGE_SHIFT;
			continue;
		}
		if (--tries == 0)
			break;
		/* The call above woke the page daemon if it has work. */
		error = kpause("drmpg", true,
		    MAX(1, mstohz(DRM618_PGALLOC_MS)), NULL);
		if (error == EINTR || error == ERESTART) {
			error = EINTR;
			break;
		}
		error = 0;
	}
	if (done == size)
		return 0;
	uvm_pglistfree(pgl);
	TAILQ_INIT(pgl);
	if (error == ENOMEM && retry && ratecheck(&said, &interval))
		printf("drm618: no %ju bytes of free pages below %#jx\n",
		    (uintmax_t)size, (uintmax_t)high);
	return error;
}

/* ---- one page of kernel memory ----------------------------------------------- */

struct page *
alloc_page(gfp_t gfp)
{
	struct pglist pgl;
	struct vm_page *pg;
	paddr_t high = (gfp & __GFP_DMA32) ? 0xffffffffUL : (paddr_t)-1;

	TAILQ_INIT(&pgl);
	if (drm618_pglistalloc(PAGE_SIZE, high, PAGE_SIZE, &pgl, 1,
	    (gfp & __GFP_NORETRY) == 0) != 0)
		return NULL;
	pg = TAILQ_FIRST(&pgl);
	if (gfp & __GFP_ZERO)
		clear_page((void *)DRM618_PA_TO_KVA(VM_PAGE_TO_PHYS(pg)));
	return container_of(pg, struct page, p_vmp);
}

void
__free_page(struct page *page)
{
	struct pglist pgl;

	/* locks in a page that goes: the records of a kernel with LOCKDEBUG (see linux/slab.h) */
	lockdebug_mem_forget(__func__, __LINE__, page_address(page), PAGE_SIZE);
	TAILQ_INIT(&pgl);
	TAILQ_INSERT_TAIL(&pgl, &page->p_vmp, pageq.queue);
	uvm_pglistfree(&pgl);
}

/* ---- vmap, and the pages of an io_mapping ---------------------------------------- */

void *
drm618_vmap(struct page **pages, unsigned int npages, int cache, int prot)
{
	struct io_range *r;
	vaddr_t va;
	unsigned int i;

	r = kmem_alloc(sizeof(*r), KM_SLEEP);
	va = uvm_km_alloc(kernel_map, (vsize_t)npages << PAGE_SHIFT, 0,
	    UVM_KMF_VAONLY | UVM_KMF_NOWAIT);
	if (va == 0) {
		kmem_free(r, sizeof(*r));
		return NULL;
	}
	for (i = 0; i < npages; i++)
		pmap_kenter_pa(va + (vaddr_t)i * PAGE_SIZE,
		    VM_PAGE_TO_PHYS(&pages[i]->p_vmp), prot, cache);
	pmap_update(pmap_kernel());
	r->va = va;
	r->size = (vsize_t)npages << PAGE_SHIFT;
	mutex_lock(&drm618_io_lock);
	LIST_INSERT_HEAD(&io_ranges, r, link);
	mutex_unlock(&drm618_io_lock);
	return (void *)va;
}

void *
io_mapping_map_local_wc(struct io_mapping *iomap, resource_size_t offset)
{

	return drm618_ioremap(iomap->base + offset, PAGE_SIZE, PMAP_WRITE_COMBINE);
}

void
io_mapping_unmap_local(void *addr)
{

	drm618_iounmap(addr);
}

/* ---- pages of an order, a page as an address, the page of a pfn, vmap of pfns --------- */

/*
 * A block of 2^order pages, contiguous and aligned to its size, as Linux's
 * alloc_pages gives it.  The pages of the block are the consecutive vm_pages of
 * its physical range (drm618_nth_page walks them).  NULL when no such block is
 * free: the caller (i915 internal objects) tries a lower order.
 */
struct page *
alloc_pages(gfp_t gfp, unsigned int order)
{
	struct pglist pgl;
	struct vm_page *pg;
	paddr_t high = (gfp & __GFP_DMA32) ? 0xffffffffUL : (paddr_t)-1;
	size_t size = (size_t)PAGE_SIZE << order;

	TAILQ_INIT(&pgl);
	if (drm618_pglistalloc(size, high, size, &pgl, 1,
	    (gfp & __GFP_NORETRY) == 0) != 0)
		return NULL;
	pg = TAILQ_FIRST(&pgl);
	if (gfp & __GFP_ZERO)
		memset((void *)DRM618_PA_TO_KVA(VM_PAGE_TO_PHYS(pg)), 0, size);
	return container_of(pg, struct page, p_vmp);
}

void
__free_pages(struct page *page, unsigned int order)
{
	struct pglist pgl;
	paddr_t pa = VM_PAGE_TO_PHYS(&page->p_vmp);
	unsigned int i;

	lockdebug_mem_forget(__func__, __LINE__, page_address(page), (size_t)PAGE_SIZE << order);
	TAILQ_INIT(&pgl);
	for (i = 0; i < (1u << order); i++) {
		struct vm_page *pg = PHYS_TO_VM_PAGE(pa + (paddr_t)i * PAGE_SIZE);

		if (pg == NULL) {
			printf("drm618: __free_pages: no page at %#jx, order %u\n",
			    (uintmax_t)pa, order);
			break;
		}
		TAILQ_INSERT_TAIL(&pgl, pg, pageq.queue);
	}
	uvm_pglistfree(&pgl);
}

unsigned long
__get_free_page(gfp_t gfp)
{
	struct page *page = alloc_page(gfp);

	return page == NULL ? 0 : (unsigned long)page_address(page);
}

void
free_page(unsigned long addr)
{
	struct vm_page *pg;
	paddr_t pa;

	if (addr == 0)
		return;
	pa = drm618_kva_to_pa((const void *)addr);
	pg = pa == 0 ? NULL : PHYS_TO_VM_PAGE(pa & ~(paddr_t)(PAGE_SIZE - 1));
	if (pg == NULL) {
		printf("drm618: free_page of %#lx, not a page of the kernel\n", addr);
		return;
	}
	__free_page(container_of(pg, struct page, p_vmp));
}

/*
 * The page of a frame number.  A frame that is not memory of the kernel (a device
 * BAR, stolen memory) has no page: the answer is NULL, and the console says so once.
 */
struct page *
drm618_pfn_to_page(unsigned long pfn)
{
	static volatile unsigned said;
	struct vm_page *pg = PHYS_TO_VM_PAGE((paddr_t)pfn << PAGE_SHIFT);

	if (pg == NULL) {
		if (atomic_swap_uint(&said, 1) == 0)
			printf("drm618: pfn_to_page of frame %#lx, not memory of the kernel: no page\n",
			    pfn);
		return NULL;
	}
	return container_of(pg, struct page, p_vmp);
}

/* A mapping of frames (device memory too) with the cache attribute of prot; vunmap undoes it. */
void *
vmap_pfn(unsigned long *pfns, unsigned int count, pgprot_t prot)
{
	struct io_range *r;
	vaddr_t va;
	unsigned int i;
	int vprot = (prot & UVM_PROT_ALL) != 0 ? (prot & UVM_PROT_ALL) : UVM_PROT_RW;

	r = kmem_alloc(sizeof(*r), KM_SLEEP);
	va = uvm_km_alloc(kernel_map, (vsize_t)count << PAGE_SHIFT, 0,
	    UVM_KMF_VAONLY | UVM_KMF_NOWAIT);
	if (va == 0) {
		kmem_free(r, sizeof(*r));
		return NULL;
	}
	for (i = 0; i < count; i++)
		pmap_kenter_pa(va + (vaddr_t)i * PAGE_SIZE,
		    (paddr_t)pfns[i] << PAGE_SHIFT, vprot, prot & ~(pgprot_t)UVM_PROT_ALL);
	pmap_update(pmap_kernel());
	r->va = va;
	r->size = (vsize_t)count << PAGE_SHIFT;
	mutex_lock(&drm618_io_lock);
	LIST_INSERT_HEAD(&io_ranges, r, link);
	mutex_unlock(&drm618_io_lock);
	return (void *)va;
}
