/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 EmberBSD contributors.
 *
 * DMA memory, user contexts and buffer objects.  All functions except the
 * ivpu_dmamem_* functions run with sc_lock held.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/kmem.h>
#include <sys/systm.h>
#include <sys/vmem.h>

#include <uvm/uvm.h>
#include <uvm/uvm_aobj.h>

#include "ivpuvar.h"

static int
ivpu_dmamem_alloc_common(struct ivpu_softc *sc, size_t size, size_t align,
    int maxsegs, struct ivpu_dmamem *dm)
{
	int error;

	dm->size = size;
	dm->maxsegs = maxsegs;
	dm->segs = kmem_zalloc(dm->maxsegs * sizeof(*dm->segs), KM_SLEEP);

	error = bus_dmamem_alloc(sc->sc_dmat, size, align, 0, dm->segs,
	    dm->maxsegs, &dm->nsegs, BUS_DMA_WAITOK);
	if (error)
		goto free_segs;
	error = bus_dmamem_map(sc->sc_dmat, dm->segs, dm->nsegs, size,
	    &dm->kva, BUS_DMA_WAITOK | BUS_DMA_COHERENT);
	if (error)
		goto free_mem;
	error = bus_dmamap_create(sc->sc_dmat, size, dm->maxsegs, size, 0,
	    BUS_DMA_WAITOK, &dm->map);
	if (error)
		goto unmap;
	error = bus_dmamap_load(sc->sc_dmat, dm->map, dm->kva, size, NULL,
	    BUS_DMA_WAITOK);
	if (error)
		goto destroy;
	memset(dm->kva, 0, size);
	return 0;

destroy:
	bus_dmamap_destroy(sc->sc_dmat, dm->map);
unmap:
	bus_dmamem_unmap(sc->sc_dmat, dm->kva, size);
free_mem:
	bus_dmamem_free(sc->sc_dmat, dm->segs, dm->nsegs);
free_segs:
	kmem_free(dm->segs, dm->maxsegs * sizeof(*dm->segs));
	memset(dm, 0, sizeof(*dm));
	return error;
}

/* Allocate zeroed, page scattered memory below the device address limit. */
int
ivpu_dmamem_alloc(struct ivpu_softc *sc, size_t size, struct ivpu_dmamem *dm)
{

	memset(dm, 0, sizeof(*dm));
	size = round_page(size);
	return ivpu_dmamem_alloc_common(sc, size, PAGE_SIZE,
	    size >> PAGE_SHIFT, dm);
}

/* One segment, aligned to its size (a power of two or less than a page). */
int
ivpu_dmamem_alloc_contig(struct ivpu_softc *sc, size_t size,
    struct ivpu_dmamem *dm)
{

	memset(dm, 0, sizeof(*dm));
	size = round_page(size);
	KASSERT(powerof2(size));
	return ivpu_dmamem_alloc_common(sc, size, size, 1, dm);
}

void
ivpu_dmamem_free(struct ivpu_softc *sc, struct ivpu_dmamem *dm)
{

	if (dm->size == 0)
		return;
	bus_dmamap_unload(sc->sc_dmat, dm->map);
	bus_dmamap_destroy(sc->sc_dmat, dm->map);
	bus_dmamem_unmap(sc->sc_dmat, dm->kva, dm->size);
	bus_dmamem_free(sc->sc_dmat, dm->segs, dm->nsegs);
	kmem_free(dm->segs, dm->maxsegs * sizeof(*dm->segs));
	memset(dm, 0, sizeof(*dm));
}

/* A driver buffer in the global context. */
int
ivpu_gbuf_alloc(struct ivpu_softc *sc, size_t size, struct ivpu_gbuf *buf)
{
	vmem_addr_t va;
	int error;

	size = round_page(size);
	error = ivpu_dmamem_alloc(sc, size, &buf->mem);
	if (error)
		return error;
	error = vmem_alloc(sc->sc_va_global, size, VM_NOSLEEP | VM_INSTANTFIT,
	    &va);
	if (error)
		goto free_mem;
	buf->vaddr = va;
	error = ivpu_mmu_map_mem(sc, sc->sc_mmu.global_pgd, va, &buf->mem);
	if (error)
		goto free_va;
	error = ivpu_mmu_flush(sc, IVPU_SSID_GLOBAL);
	if (error)
		goto unmap;
	return 0;

unmap:
	ivpu_mmu_unmap(sc, sc->sc_mmu.global_pgd, va, size);
	if (sc->sc_dead)
		return error;	/* keep the pages */
free_va:
	vmem_free(sc->sc_va_global, va, size);
free_mem:
	ivpu_dmamem_free(sc, &buf->mem);
	return error;
}

void
ivpu_gbuf_free(struct ivpu_softc *sc, struct ivpu_gbuf *buf)
{

	if (buf->mem.size == 0)
		return;
	ivpu_mmu_unmap(sc, sc->sc_mmu.global_pgd, buf->vaddr, buf->mem.size);
	(void)ivpu_mmu_flush(sc, IVPU_SSID_GLOBAL);
	if (sc->sc_dead)
		return;		/* keep the pages */
	vmem_free(sc->sc_va_global, buf->vaddr, buf->mem.size);
	ivpu_dmamem_free(sc, &buf->mem);
}

static vmem_t *
ivpu_va_create(const char *name, uint64_t base, uint64_t size)
{

	return vmem_create(name, base, size, PAGE_SIZE, NULL, NULL, NULL, 0,
	    VM_SLEEP, IPL_NONE);
}

int
ivpu_ctx_create(struct ivpu_softc *sc, struct ivpu_ctx **ctxp)
{
	struct ivpu_ctx *ctx;
	unsigned n;
	int error;

	KASSERT(mutex_owned(&sc->sc_lock));

	if (sc->sc_dead)
		return EIO;
	for (n = 0; n < IVPU_NUM_CONTEXTS; n++) {
		if ((sc->sc_ssid_map[n / 64] & __BIT(n % 64)) == 0)
			break;
	}
	if (n == IVPU_NUM_CONTEXTS)
		return EBUSY;

	ctx = kmem_zalloc(sizeof(*ctx), KM_SLEEP);
	ctx->sc = sc;
	ctx->ssid = IVPU_SSID_FIRST_USER + n;
	ctx->next_handle = 1;
	LIST_INIT(&ctx->bos);
	error = ivpu_mmu_ctx_alloc(sc, ctx->ssid, &ctx->pgd);
	if (error) {
		kmem_free(ctx, sizeof(*ctx));
		return error;
	}
	ctx->va_user = ivpu_va_create("ivpuuser", IVPU_VA_USER_START,
	    IVPU_VA_USER_SIZE);
	ctx->va_shave = ivpu_va_create("ivpushave", IVPU_VA_SHAVE_START,
	    IVPU_VA_SHAVE_SIZE);
	ctx->va_dma = ivpu_va_create("ivpudma", IVPU_VA_DMA_START,
	    IVPU_VA_DMA_SIZE);

	sc->sc_ssid_map[n / 64] |= __BIT(n % 64);
	LIST_INSERT_HEAD(&sc->sc_ctxs, ctx, link);
	*ctxp = ctx;
	return 0;
}

/* The caller has released all jobs and command queues of the context. */
void
ivpu_ctx_destroy(struct ivpu_softc *sc, struct ivpu_ctx *ctx)
{
	struct ivpu_bo *bo;
	unsigned n = ctx->ssid - IVPU_SSID_FIRST_USER;

	KASSERT(mutex_owned(&sc->sc_lock));
	KASSERT(ctx->njobs == 0);

	while ((bo = LIST_FIRST(&ctx->bos)) != NULL)
		ivpu_bo_close(sc, ctx, bo);
	KASSERT(ctx->nbos == 0);

	ivpu_mmu_ctx_free(sc, ctx->ssid, ctx->pgd);
	vmem_destroy(ctx->va_user);
	vmem_destroy(ctx->va_shave);
	vmem_destroy(ctx->va_dma);
	LIST_REMOVE(ctx, link);
	sc->sc_ssid_map[n / 64] &= ~__BIT(n % 64);
	kmem_free(ctx, sizeof(*ctx));
}

/*
 * Create a buffer object: wired anonymous memory, mapped into the context.
 * With "handle" false the buffer belongs to the driver and userland cannot
 * name it.
 */
int
ivpu_bo_create(struct ivpu_softc *sc, struct ivpu_ctx *ctx, size_t size,
    uint32_t flags, bool handle, struct ivpu_bo **bop)
{
	struct pglist pages;
	struct vm_page *pg;
	struct ivpu_bo *bo;
	vmem_addr_t va;
	size_t done = 0;
	int error;

	KASSERT(mutex_owned(&sc->sc_lock));

	if (sc->sc_dead)
		return EIO;
	if (size == 0 || size > IVPU_BO_SIZE_MAX || (flags & ~IVPU_BO_FLAGS))
		return EINVAL;
	if (handle && ctx->nbos >= IVPU_BO_PER_CTX_MAX)
		return ENOSPC;
	size = round_page(size);

	bo = kmem_zalloc(sizeof(*bo), KM_SLEEP);
	bo->flags = flags;
	bo->size = size;
	bo->refs = 1;
	bo->arena = (flags & IVPU_BO_DMA_MEM) ? ctx->va_dma :
	    (flags & IVPU_BO_HIGH_MEM) ? ctx->va_shave : ctx->va_user;

	error = vmem_alloc(bo->arena, size, VM_NOSLEEP | VM_INSTANTFIT, &va);
	if (error)
		goto free_bo;
	bo->vaddr = va;

	bo->uobj = uao_create(size, 0);
	TAILQ_INIT(&pages);
	error = uvm_obj_wirepages(bo->uobj, 0, size, &pages);
	if (error)
		goto detach;

	TAILQ_FOREACH(pg, &pages, pageq.queue) {
		const paddr_t pa = VM_PAGE_TO_PHYS(pg);

		if ((pa >> IVPU_DMA_BITS) != 0) {
			error = ENOMEM;
			goto unmap;
		}
		error = ivpu_mmu_map_page(sc, ctx->pgd, va + done, pa);
		if (error)
			goto unmap;
		done += PAGE_SIZE;
	}
	KASSERT(done == size);
	error = ivpu_mmu_flush(sc, ctx->ssid);
	if (error)
		goto unmap;

	if (handle) {
		bo->handle = ctx->next_handle++;
		LIST_INSERT_HEAD(&ctx->bos, bo, link);
		ctx->nbos++;
	}
	*bop = bo;
	return 0;

unmap:
	ivpu_mmu_unmap(sc, ctx->pgd, va, done);
	(void)ivpu_mmu_flush(sc, ctx->ssid);
	if (sc->sc_dead) {
		LIST_INSERT_HEAD(&sc->sc_retained_bos, bo, link);
		return error;
	}
	uvm_obj_unwirepages(bo->uobj, 0, size);
detach:
	uao_detach(bo->uobj);
	vmem_free(bo->arena, va, size);
free_bo:
	kmem_free(bo, sizeof(*bo));
	return error;
}

struct ivpu_bo *
ivpu_bo_lookup(struct ivpu_ctx *ctx, uint32_t handle)
{
	struct ivpu_bo *bo;

	LIST_FOREACH(bo, &ctx->bos, link) {
		if (bo->handle == handle)
			return bo;
	}
	return NULL;
}

/* Drop one reference.  A user mapping keeps the pages, not the NPU entry. */
void
ivpu_bo_rele(struct ivpu_softc *sc, struct ivpu_ctx *ctx, struct ivpu_bo *bo)
{

	KASSERT(mutex_owned(&sc->sc_lock));
	KASSERT(bo->refs > 0);
	if (--bo->refs > 0)
		return;
	if (sc->sc_dead) {
		/* Reset failed. Keep the DMA mapping and its wired pages. */
		LIST_INSERT_HEAD(&sc->sc_retained_bos, bo, link);
		return;
	}

	ivpu_mmu_unmap(sc, ctx->pgd, bo->vaddr, bo->size);
	(void)ivpu_mmu_flush(sc, ctx->ssid);
	if (sc->sc_dead) {
		/* The reset after a failed invalidation failed too. */
		LIST_INSERT_HEAD(&sc->sc_retained_bos, bo, link);
		return;
	}
	uvm_obj_unwirepages(bo->uobj, 0, bo->size);
	uao_detach(bo->uobj);
	vmem_free(bo->arena, bo->vaddr, bo->size);
	kmem_free(bo, sizeof(*bo));
}

/* Remove the handle of a buffer.  A running job still holds a reference. */
void
ivpu_bo_close(struct ivpu_softc *sc, struct ivpu_ctx *ctx, struct ivpu_bo *bo)
{

	LIST_REMOVE(bo, link);
	ctx->nbos--;
	ivpu_bo_rele(sc, ctx, bo);
}
