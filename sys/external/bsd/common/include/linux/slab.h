/*	$NetBSD: slab.h,v 1.13 2021/12/22 18:04:53 thorpej Exp $	*/

/*-
 * Copyright (c) 2013 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Taylor R. Campbell.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef _LINUX_SLAB_H_
#define _LINUX_SLAB_H_

#include <sys/kmem.h>

#include <machine/limits.h>

#include <uvm/uvm_extern.h>	/* For PAGE_SIZE.  */

#include <linux/gfp.h>
#include <linux/overflow.h>
#include <linux/rcupdate.h>

#define	ARCH_KMALLOC_MINALIGN	4 /* XXX ??? */

struct linux_malloc {
	size_t	lm_size;
	bool	lm_run;
} __aligned(ALIGNBYTES + 1);

static inline int
linux_gfp_to_kmem(gfp_t gfp)
{
	int flags = 0;

	/* This has no meaning to us.  */
	gfp &= ~__GFP_NOWARN;
	gfp &= ~__GFP_RECLAIMABLE;

	/* Pretend this was the same as not passing __GFP_WAIT.  */
	if (ISSET(gfp, __GFP_NORETRY)) {
		gfp &= ~__GFP_NORETRY;
		gfp &= ~__GFP_WAIT;
	}

	if (ISSET(gfp, __GFP_ZERO)) {
		gfp &= ~__GFP_ZERO;
	}

	/*
	 * XXX Handle other cases as they arise -- prefer to fail early
	 * rather than allocate memory without respecting parameters we
	 * don't understand.
	 */
	KASSERT((gfp == GFP_ATOMIC) || (gfp == GFP_NOWAIT) ||
	    ((gfp & ~__GFP_WAIT) == (GFP_KERNEL & ~__GFP_WAIT)));

	if (ISSET(gfp, __GFP_WAIT)) {
		flags |= KM_SLEEP;
		gfp &= ~__GFP_WAIT;
	} else {
		flags |= KM_NOSLEEP;
	}

	return flags;
}

static inline size_t
ksize(const void *ptr)
{
	const struct linux_malloc *lm = ptr;

	return ptr == NULL ? 0 : lm[-1].lm_size;
}

/*
 * Only kmalloc promises adjacent physical pages. Use the native heap
 * for virtual buffers and small requests. A pool object can straddle
 * a page even when the requested payload fits in one page.
 */
static inline void *
linux_malloc_block(size_t size, gfp_t gfp, bool contiguous)
{
	struct linux_malloc *lm;
	const int flags = linux_gfp_to_kmem(gfp);
	size_t len;

	if (size > SIZE_MAX - sizeof(*lm) - PAGE_SIZE)
		return NULL;
	len = sizeof(*lm) + size;
	if (contiguous && len > PAGE_SIZE && flags == KM_SLEEP) {
		vmem_addr_t va;

		if (uvm_km_kmem_alloc_contig(kmem_va_arena, round_page(len),
		    &va) != 0)
			return NULL;
		lm = (struct linux_malloc *)va;
		lm->lm_run = true;
	} else {
		lm = kmem_intr_alloc(len, flags);
		if (lm == NULL)
			return NULL;
		lm->lm_run = false;
		if (contiguous && size > PAGE_SIZE -
		    ((vaddr_t)(lm + 1) & (PAGE_SIZE - 1))) {
			vaddr_t va = trunc_page((vaddr_t)(lm + 1));
			const vaddr_t last = (vaddr_t)(lm + 1) + size - 1;
			paddr_t prev, pa;

			if (!pmap_extract(pmap_kernel(), va, &prev))
				goto fail;
			while (va < trunc_page(last)) {
				va += PAGE_SIZE;
				if (!pmap_extract(pmap_kernel(), va, &pa) ||
				    pa != prev + PAGE_SIZE)
					goto fail;
				prev = pa;
			}
		}
	}
	lm->lm_size = size;
	if (gfp & __GFP_ZERO)
		memset(lm + 1, 0, size);
	return lm + 1;

fail:
	kmem_intr_free(lm, len);
	return NULL;
}

static inline void *
kmalloc(size_t size, gfp_t gfp)
{

	return linux_malloc_block(size, gfp, true);
}

static inline void *
kzalloc(size_t size, gfp_t gfp)
{
	return kmalloc(size, gfp | __GFP_ZERO);
}

static inline void *
kmalloc_array(size_t n, size_t size, gfp_t gfp)
{
	if ((size != 0) && (n > (SIZE_MAX / size)))
		return NULL;
	return kmalloc(n * size, gfp);
}

static inline void *
kcalloc(size_t n, size_t size, gfp_t gfp)
{
	return kmalloc_array(n, size, (gfp | __GFP_ZERO));
}

static inline void
kfree(const void *ptr)
{
	struct linux_malloc *lm;
	size_t len;

	if (ptr == NULL)
		return;
	lm = (struct linux_malloc *)__UNCONST(ptr) - 1;
	len = sizeof(*lm) + lm->lm_size;
#ifdef LINUX_KFREE_FORGET
	LINUX_KFREE_FORGET(lm, len);
#endif
	if (lm->lm_run)
		uvm_km_kmem_free(kmem_va_arena, (vmem_addr_t)lm, len);
	else
		kmem_intr_free(lm, len);
}

static inline void *
linux_realloc_block(void *ptr, size_t size, gfp_t gfp, bool contiguous)
{
	void *p = linux_malloc_block(size, gfp, contiguous);

	if (p != NULL && ptr != NULL) {
		memcpy(p, ptr, MIN(ksize(ptr), size));
		kfree(ptr);
	}
	return p;
}

static inline void *
krealloc(void *ptr, size_t size, gfp_t gfp)
{

	return linux_realloc_block(ptr, size, gfp, true);
}

#define	SLAB_HWCACHE_ALIGN	__BIT(0)
#define	SLAB_RECLAIM_ACCOUNT	__BIT(1)
#define	SLAB_TYPESAFE_BY_RCU	__BIT(2)

struct kmem_cache {
	pool_cache_t	kc_pool_cache;
	size_t		kc_size;
	void		(*kc_ctor)(void *);
	void		(*kc_dtor)(void *);
};

static int
kmem_cache_ctor(void *cookie, void *ptr, int flags __unused)
{
	struct kmem_cache *const kc = cookie;

	if (kc->kc_ctor)
		(*kc->kc_ctor)(ptr);

	return 0;
}

static void
kmem_cache_dtor(void *cookie, void *ptr)
{
	struct kmem_cache *const kc = cookie;

	if (kc->kc_dtor)
		(*kc->kc_dtor)(ptr);
}

/* XXX extension */
static inline struct kmem_cache *
kmem_cache_create_dtor(const char *name, size_t size, size_t align,
    unsigned long flags, void (*ctor)(void *), void (*dtor)(void *))
{
	struct kmem_cache *kc;
	int pcflags = 0;

	if (ISSET(flags, SLAB_HWCACHE_ALIGN))
		align = roundup(MAX(1, align), CACHE_LINE_SIZE);
	if (ISSET(flags, SLAB_TYPESAFE_BY_RCU))
		pcflags |= PR_PSERIALIZE;

	kc = kmem_alloc(sizeof(*kc), KM_SLEEP);
	kc->kc_pool_cache = pool_cache_init(size, align, 0, pcflags, name, NULL,
	    IPL_VM, &kmem_cache_ctor, dtor != NULL ? &kmem_cache_dtor : NULL,
	    kc);
	kc->kc_size = size;
	kc->kc_ctor = ctor;
	kc->kc_dtor = dtor;

	return kc;
}

static inline struct kmem_cache *
kmem_cache_create(const char *name, size_t size, size_t align,
    unsigned long flags, void (*ctor)(void *))
{
	return kmem_cache_create_dtor(name, size, align, flags, ctor, NULL);
}

#define	KMEM_CACHE(T, F)						      \
	kmem_cache_create(#T, sizeof(struct T), __alignof__(struct T),	      \
	    (F), NULL)

static inline void
kmem_cache_destroy(struct kmem_cache *kc)
{

	pool_cache_destroy(kc->kc_pool_cache);
	kmem_free(kc, sizeof(*kc));
}

static inline void *
kmem_cache_alloc(struct kmem_cache *kc, gfp_t gfp)
{
	int flags = 0;
	void *ptr;

	if (gfp & __GFP_WAIT)
		flags |= PR_WAITOK;
	else
		flags |= PR_NOWAIT;

	ptr = pool_cache_get(kc->kc_pool_cache, flags);
	if (ptr == NULL)
		return NULL;

	if (ISSET(gfp, __GFP_ZERO))
		(void)memset(ptr, 0, kc->kc_size);

	return ptr;
}

static inline void *
kmem_cache_zalloc(struct kmem_cache *kc, gfp_t gfp)
{

	return kmem_cache_alloc(kc, (gfp | __GFP_ZERO));
}

static inline void
kmem_cache_free(struct kmem_cache *kc, void *ptr)
{

	pool_cache_put(kc->kc_pool_cache, ptr);
}

static inline void
kmem_cache_shrink(struct kmem_cache *kc)
{

	pool_cache_reclaim(kc->kc_pool_cache);
}

#endif  /* _LINUX_SLAB_H_ */
