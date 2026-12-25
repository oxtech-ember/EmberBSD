/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  The fault path of a TTM
 * buffer object on uvm, written to the interface of include/drm/ttm/ttm_bo.h
 * (MIT) after the 5.6 replacement ttm/ttm_bo_vm.c of this tree (NetBSD
 * Foundation, BSD-2-Clause) that did the same for the old TTM.
 *
 * GEM maps TTM objects through drm618_vma.c. The driver supplies the TTM
 * object in the VMA and uses ttm_bo_vm_fault_reserved after acquiring its
 * reservation.  System memory is mapped by its pages; TTM_PL_VRAM by the
 * frames of the io memory (a BAR window that the driver registered with
 * drm618_aperture_register).  Waiting, populating backing pages and reserving
 * io memory run outside the UVM map locks.  A driver whose io_mem_reserve may
 * take the io memory of another object away must keep the faulting object out
 * of that choice while it calls ttm_bo_vm_fault_reserved (nouveau does).
 *
 * The standalone TTM UVM pager has its own entry points:
 *
 *   ttm_bo_uvm_create(bo)  a uvm_object that maps the object; the reference of
 *                          the uvm_object holds one of the buffer object
 *   pgo_fault              reserve the object (try-lock: uvm holds the map
 *                          locks, a failure drops them and the fault is
 *                          retried), wait for a pipelined move, reserve the
 *                          io memory, populate the tt, then pmap_enter the
 *                          page: the page of the tt, or the physical address
 *                          of the aperture (bus.offset), with the cache
 *                          attribute of the object (ttm_io_prot).
 *
 * A mapping of the object (a GEM mmap) takes the uvm_object with
 * uvm_map and drops it by uvm_unmap.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/kmem.h>
#include <sys/systm.h>

#include <uvm/uvm.h>
#include <uvm/uvm_extern.h>
#include <uvm/uvm_fault.h>

#include <linux/dma-resv.h>
#include <linux/mm.h>

#include <drm/ttm/ttm_backup.h>
#include <drm/ttm/ttm_bo.h>
#include <drm/ttm/ttm_device.h>
#include <drm/ttm/ttm_placement.h>
#include <drm/ttm/ttm_resource.h>
#include <drm/ttm/ttm_tt.h>

/*
 * pmap_enter is a weak alias of pmap_enter_default on x86, and the module
 * loader does not bind to weak kernel symbols: name the definition.
 */
#if defined(__x86_64__) || defined(__i386__)
int	pmap_enter_default(struct pmap *, vaddr_t, paddr_t, vm_prot_t, u_int);
#define	drm618_pmap_enter	pmap_enter_default
#else
#define	drm618_pmap_enter	pmap_enter
#endif

struct ttm_bo_uvm {
	struct uvm_object		uobj;
	struct ttm_buffer_object	*bo;
};

static const struct uvm_pagerops ttm_bo_uvm_pagerops;

struct uvm_object	*ttm_bo_uvm_create(struct ttm_buffer_object *);

/* GEM is the initial member of the TTM object stored in vm_private_data. */
CTASSERT(offsetof(struct ttm_buffer_object, base) == 0);

void
ttm_bo_vm_open(struct vm_area_struct *vma)
{

	drm_gem_vm_open(vma);
}

void
ttm_bo_vm_close(struct vm_area_struct *vma)
{

	/* The native pager shares this VMA across splits and forks. */
	drm_gem_vm_close(vma);
}

static struct page *
ttm_bo_vm_tt_page(struct ttm_tt *tt, pgoff_t index)
{

	if (tt == NULL || tt->pages == NULL || index >= tt->num_pages ||
	    ttm_backup_page_ptr_is_handle(tt->pages[index]))
		return NULL;
	return tt->pages[index];
}

/* The driver only calls the GEM fault path for CPU-mappable system pages. */
static bool
ttm_bo_vm_sysmem(struct ttm_buffer_object *bo)
{
	const struct ttm_resource *res = bo->resource;
	const struct ttm_tt *tt = bo->ttm;

	return res != NULL && (res->mem_type == TTM_PL_SYSTEM ||
	    res->mem_type == TTM_PL_TT) && !res->bus.is_iomem &&
	    tt != NULL && (tt->page_flags & TTM_TT_FLAG_EXTERNAL) == 0;
}

static bool
ttm_bo_vm_vram(const struct ttm_buffer_object *bo)
{

	return bo->resource != NULL && bo->resource->mem_type == TTM_PL_VRAM;
}

/* The physical frame of page index of an object whose io memory is reserved. */
static paddr_t
ttm_bo_vm_io_pa(struct ttm_buffer_object *bo, pgoff_t index)
{

	if (bo->bdev->funcs->io_mem_pfn != NULL)
		return (paddr_t)bo->bdev->funcs->io_mem_pfn(bo, index) <<
		    PAGE_SHIFT;
	return bo->resource->bus.offset + ((paddr_t)index << PAGE_SHIFT);
}

/*
 * Reserve the io memory of an object in VRAM and make its frames pv tracked.
 * 0, or a negative Linux error; -EAGAIN when the reservation was taken away
 * again meanwhile (another object needed the space).
 */
static int
ttm_bo_vm_prepare_io(struct ttm_buffer_object *bo)
{
	struct ttm_resource *res = bo->resource;
	size_t npages = res->size >> PAGE_SHIFT, i;
	paddr_t base;
	int error;

	error = ttm_mem_io_reserve(bo->bdev, res);
	if (error)
		return error;
	if (!res->bus.is_iomem)
		return -EINVAL;
	base = READ_ONCE(res->bus.offset);
	if (base == 0)
		return -EAGAIN;
	if (bo->bdev->funcs->io_mem_pfn == NULL)
		return drm618_aperture_track(base, res->size);
	for (i = 0; i < npages; i++) {
		error = drm618_aperture_track(ttm_bo_vm_io_pa(bo, i),
		    PAGE_SIZE);
		if (error)
			return error;
	}
	return 0;
}

/*
 * The waits of a fault.  An ordinary signal does not end them (see
 * drm618_vma_dying); the end of the process does, with -EINTR.
 */
static int
ttm_bo_vm_lock(struct dma_resv *resv)
{

	/* Without a pending signal this sleeps until the holder wakes it. */
	if (dma_resv_lock_interruptible(resv, NULL) == 0)
		return 0;
	/* A signal is pending: poll, so that SIGKILL still ends the wait. */
	while (!dma_resv_trylock(resv)) {
		if (drm618_vma_dying())
			return -EINTR;
		kpause("ttmvmlk", false, 1, NULL);
	}
	return 0;
}

/* The pipelined move of an object, 15 s at most. */
static int
ttm_bo_vm_wait(struct dma_resv *resv)
{
	long waited;
	unsigned int tenth;

	for (tenth = 0; tenth < 150; tenth++) {
		waited = dma_resv_wait_timeout(resv, DMA_RESV_USAGE_KERNEL,
		    false, HZ / 10);
		if (waited != 0)
			return waited > 0 ? 0 : -EIO;
		if (drm618_vma_dying())
			return -EINTR;
	}
	return -EIO;
}

/* The VMA pager invokes this after it drops the UVM map locks. */
static vm_fault_t
ttm_bo_vm_prepare(void *arg)
{
	struct ttm_buffer_object *bo = arg;
	struct ttm_operation_ctx ctx = { .interruptible = false };
	int error;

	error = ttm_bo_vm_lock(bo->base.resv);
	if (error == 0) {
		if (!ttm_bo_vm_sysmem(bo) && !ttm_bo_vm_vram(bo))
			error = -EINVAL;
		else {
			error = ttm_bo_vm_wait(bo->base.resv);
			if (error == 0 && ttm_bo_vm_vram(bo))
				error = ttm_bo_vm_prepare_io(bo);
			else if (error == 0)
				error = ttm_tt_populate(bo->bdev, bo->ttm,
				    &ctx);
		}
		dma_resv_unlock(bo->base.resv);
	}
	drm_gem_object_put(&bo->base);
	if (error == 0 || error == -EAGAIN)
		return VM_FAULT_RETRY;
	return error == -ENOMEM ? VM_FAULT_OOM : VM_FAULT_SIGBUS;
}

vm_fault_t
ttm_bo_vm_reserve(struct ttm_buffer_object *bo, struct vm_fault *vmf)
{
	struct vm_area_struct *vma = vmf->vma;

	if ((vma->vm_flags & VM_BSD_GEM) == 0 || vma->vm_private_data != &bo->base ||
	    vma->vm_bsd_ufi == NULL || !(vmf->flags & FAULT_FLAG_RETRY_NOWAIT))
		return VM_FAULT_SIGBUS;
	return dma_resv_trylock(bo->base.resv) ? 0 : VM_FAULT_RETRY;
}

vm_fault_t
ttm_bo_vm_fault_reserved(struct vm_fault *vmf, pgprot_t prot,
    pgoff_t num_prefault __unused)
{
	struct vm_area_struct *vma = vmf->vma;
	struct ttm_buffer_object *bo = vma->vm_private_data;
	struct ttm_resource *res = bo->resource;
	struct ttm_tt *tt = bo->ttm;
	pgoff_t start = drm_vma_node_start(&bo->base.vma_node);
	pgoff_t index;
	struct page *page;
	paddr_t pa;

	if (res == NULL || vmf->pgoff < start)
		return VM_FAULT_SIGBUS;
	index = vmf->pgoff - start;
	if (index >= (bo->base.size >> PAGE_SHIFT) ||
	    index >= (res->size >> PAGE_SHIFT))
		return VM_FAULT_SIGBUS;
	if (ttm_bo_vm_vram(bo)) {
		if (!dma_resv_test_signaled(bo->base.resv,
		    DMA_RESV_USAGE_KERNEL) ||
		    (res->bus.offset == 0 && res->bus.addr == NULL))
			goto defer;
		if (!res->bus.is_iomem)
			return VM_FAULT_SIGBUS;
		pa = ttm_bo_vm_io_pa(bo, index);
		if (!drm618_aperture_tracked(pa))
			goto defer;
		return vmf_insert_pfn_prot(vma, vmf->address, pa >> PAGE_SHIFT,
		    ttm_io_prot(bo, res, prot));
	}
	if (!ttm_bo_vm_sysmem(bo) || index >= tt->num_pages)
		return VM_FAULT_SIGBUS;
	if (!dma_resv_test_signaled(bo->base.resv, DMA_RESV_USAGE_KERNEL) ||
	    !ttm_tt_is_populated(tt))
		goto defer;
	page = ttm_bo_vm_tt_page(tt, index);
	if (page == NULL)
		return VM_FAULT_SIGBUS;
	pa = VM_PAGE_TO_PHYS(&page->p_vmp);
	return vmf_insert_pfn_prot(vma, vmf->address, pa >> PAGE_SHIFT,
	    ttm_io_prot(bo, res, prot));

defer:
	/* The caller releases the reservation on RETRY_NOWAIT. */
	KASSERT(vmf->flags & FAULT_FLAG_RETRY_NOWAIT);
	drm_gem_object_get(&bo->base);
	drm618_vma_defer_fault(vmf, ttm_bo_vm_prepare, bo);
	return VM_FAULT_RETRY;
}

static struct ttm_bo_uvm *
to_uvm(struct uvm_object *uobj)
{

	return container_of(uobj, struct ttm_bo_uvm, uobj);
}

/* A uvm object that maps bo; one reference, and one of bo is held. */
struct uvm_object *
ttm_bo_uvm_create(struct ttm_buffer_object *bo)
{
	struct ttm_bo_uvm *u = kmem_zalloc(sizeof(*u), KM_SLEEP);

	uvm_obj_init(&u->uobj, &ttm_bo_uvm_pagerops, true, 1);
	kref_get(&bo->kref);
	u->bo = bo;
	return &u->uobj;
}

static void
ttm_bo_uvm_reference(struct uvm_object *uobj)
{

	rw_enter(uobj->vmobjlock, RW_WRITER);
	uobj->uo_refs++;
	rw_exit(uobj->vmobjlock);
}

static void
ttm_bo_uvm_detach(struct uvm_object *uobj)
{
	struct ttm_bo_uvm *u = to_uvm(uobj);

	rw_enter(uobj->vmobjlock, RW_WRITER);
	if (--uobj->uo_refs > 0) {
		rw_exit(uobj->vmobjlock);
		return;
	}
	rw_exit(uobj->vmobjlock);
	ttm_bo_put(u->bo);
	uvm_obj_destroy(&u->uobj, true);
	kmem_free(u, sizeof(*u));
}

/*
 * Reserve for a fault: a try-lock (the fault holds the map locks), and on a
 * failure give them up and wait for the object to be released; the fault is
 * retried (ERESTART).
 */
static int
ttm_bo_uvm_reserve(struct ttm_buffer_object *bo, struct uvm_faultinfo *ufi)
{

	if (__predict_false(!dma_resv_trylock(bo->base.resv))) {
		kref_get(&bo->kref);
		uvmfault_unlockall(ufi, ufi->entry->aref.ar_amap, NULL);
		if (dma_resv_lock_interruptible(bo->base.resv, NULL) == 0)
			dma_resv_unlock(bo->base.resv);
		ttm_bo_put(bo);
		return ERESTART;
	}
	return 0;
}

static int
ttm_bo_uvm_fault_reserved(struct ttm_buffer_object *bo, struct uvm_faultinfo *ufi,
    vaddr_t vaddr, struct vm_page **pps, int npages, int centeridx, int flags)
{
	struct ttm_device *bdev = bo->bdev;
	struct ttm_resource *res = bo->resource;
	vm_prot_t vm_prot = ufi->entry->protection;
	pgprot_t prot;
	voff_t uoffset;
	unsigned startpage, i;
	int error, ret = 0;

	/* Pages that were imported are the exporter's: not mapped here. */
	if (bo->ttm != NULL && (bo->ttm->page_flags & TTM_TT_FLAG_EXTERNAL))
		return EINVAL;	/* SIGBUS */
	if (res == NULL)
		return EINVAL;

	/* A pipelined move is in flight: let it end without the map locks. */
	if (!dma_resv_test_signaled(bo->base.resv, DMA_RESV_USAGE_KERNEL)) {
		kref_get(&bo->kref);
		uvmfault_unlockall(ufi, ufi->entry->aref.ar_amap, NULL);
		(void)dma_resv_wait_timeout(bo->base.resv, DMA_RESV_USAGE_KERNEL,
		    true, MAX_SCHEDULE_TIMEOUT);
		dma_resv_unlock(bo->base.resv);
		ttm_bo_put(bo);
		return ERESTART;
	}

	error = ttm_mem_io_reserve(bdev, res);
	if (error)
		return EINVAL;	/* SIGBUS */
	prot = ttm_io_prot(bo, res, vm_prot);

	if (!res->bus.is_iomem) {
		struct ttm_operation_ctx ctx = { .interruptible = false };

		if (ttm_tt_populate(bdev, bo->ttm, &ctx))
			return ENOMEM;
	}

	uoffset = ufi->entry->offset + (vaddr - ufi->entry->start);
	startpage = uoffset >> PAGE_SHIFT;
	for (i = 0; i < (unsigned)npages; i++) {
		paddr_t paddr;

		if ((flags & PGO_ALLPAGES) == 0 && (int)i != centeridx)
			continue;
		if (pps[i] == PGO_DONTCARE)
			continue;
		if ((size_t)startpage + i >= (bo->base.size >> PAGE_SHIFT)) {
			ret = EINVAL;	/* SIGBUS: beyond the object */
			break;
		}
		if (!res->bus.is_iomem) {
			struct page *page = ttm_bo_vm_tt_page(bo->ttm,
			    (pgoff_t)startpage + i);

			if (page == NULL) {
				ret = EINVAL;
				break;
			}
			paddr = VM_PAGE_TO_PHYS(&page->p_vmp);
		} else if (bdev->funcs->io_mem_pfn != NULL)
			paddr = (paddr_t)bdev->funcs->io_mem_pfn(bo, startpage + i)
			    << PAGE_SHIFT;
		else
			paddr = res->bus.offset + ((paddr_t)(startpage + i) << PAGE_SHIFT);
		ret = drm618_pmap_enter(ufi->orig_map->pmap, vaddr + (vaddr_t)i * PAGE_SIZE,
		    paddr, vm_prot, PMAP_CANFAIL | prot);
		if (ret)
			break;
	}
	pmap_update(ufi->orig_map->pmap);
	return ret;	/* 0: the access is retried */
}

static int
ttm_bo_uvm_fault(struct uvm_faultinfo *ufi, vaddr_t vaddr,
    struct vm_page **pps, int npages, int centeridx,
    vm_prot_t access_type __unused, int flags)
{
	struct uvm_object *uobj = ufi->entry->object.uvm_obj;
	struct ttm_buffer_object *bo = to_uvm(uobj)->bo;
	int ret;

	/* The object lock uvm took is not needed. */
	rw_exit(uobj->vmobjlock);

	/* Copy-on-write makes no sense for device memory. */
	if (UVM_ET_ISCOPYONWRITE(ufi->entry)) {
		ret = EINVAL;	/* SIGBUS */
		goto out;
	}
	ret = ttm_bo_uvm_reserve(bo, ufi);
	if (ret)
		return ret;	/* the locks are given up */
	ret = ttm_bo_uvm_fault_reserved(bo, ufi, vaddr, pps, npages, centeridx, flags);
	if (ret == ERESTART)
		return ret;	/* already unlocked */
	dma_resv_unlock(bo->base.resv);
out:
	uvmfault_unlockall(ufi, ufi->entry->aref.ar_amap, NULL);
	return ret;
}

static const struct uvm_pagerops ttm_bo_uvm_pagerops = {
	.pgo_reference = ttm_bo_uvm_reference,
	.pgo_detach = ttm_bo_uvm_detach,
	.pgo_fault = ttm_bo_uvm_fault,
};
