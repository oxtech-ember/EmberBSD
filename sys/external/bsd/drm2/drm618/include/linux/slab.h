/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of kfree in dist618/drm/i915 (a pointer to a
 * const object); the GPL original was not read.
 *
 * Shadow of the shared <linux/slab.h> for the 6.18 sources: kfree takes a const pointer, as in
 * Linux.  The shared one (for the 5.6 drivers) is renamed and called.
 *
 * Linux keeps no record of its locks, so the sources never destroy a lock that sits in memory
 * they free (the object goes, the lock with it).  A kernel with LOCKDEBUG does keep records, and
 * would stop at the free of memory that holds one, or at the next init of a lock at that address.
 * Every function of the layer that gives memory back therefore first drops the records of the
 * locks in it (lockdebug_mem_forget, which is empty without LOCKDEBUG).  A lock that is held
 * still stops the kernel.  An object of a cache with a constructor is not memory that dies when it
 * is freed: it stays constructed in the cache, its locks stay valid, so kmem_cache_free keeps their
 * records.  It dies when the cache lets go of it (a reclaim, the destruction of the cache): the
 * cache of the layer has a destructor for every cache with a constructor, which runs the destructor
 * of the caller first and then drops the records that are left (Linux caches such as the one of the
 * requests of i915 have a constructor that sets a lock up and no destructor).
 *
 * SLAB_TYPESAFE_BY_RCU is PR_PSERIALIZE of the pool cache here: the memory of a page goes back to the
 * page allocator only after a grace period; the objects are handed out again at once with their
 * constructed state, as the flag says.  It does not change what is said above.
 */
#ifndef _DRM618_LINUX_SLAB_H_
#define _DRM618_LINUX_SLAB_H_

#include <sys/lockdebug.h>

#define	LINUX_KFREE_FORGET(p, n) lockdebug_mem_forget(__func__, __LINE__, p, n)
#define	kmem_cache_free	drm618_shared_kmem_cache_free
#define	kmem_cache_create_dtor	drm618_shared_kmem_cache_create_dtor
#define	kmem_cache_create	drm618_shared_kmem_cache_create
#include_next <linux/slab.h>
#undef	LINUX_KFREE_FORGET
#undef	kmem_cache_free
#undef	kmem_cache_create_dtor
#undef	kmem_cache_create

/* the cache lets go of a constructed object: the destructor of the caller, then the records of the locks that are left */
static void
drm618_kmem_cache_dtor(void *cookie, void *ptr)
{
	struct kmem_cache *const kc = cookie;

	if (kc->kc_dtor != NULL)
		(*kc->kc_dtor)(ptr);
	lockdebug_mem_forget(__func__, __LINE__, ptr, kc->kc_size);
}

/* the shared kmem_cache_create_dtor, but a cache with a constructor always has a destructor (above) */
static inline struct kmem_cache *
kmem_cache_create_dtor(const char *name, size_t size, size_t align, unsigned long flags, void (*ctor)(void *),
    void (*dtor)(void *))
{
	struct kmem_cache *kc;
	int pcflags = 0;

	if (ISSET(flags, SLAB_HWCACHE_ALIGN))
		align = roundup(MAX(1, align), CACHE_LINE_SIZE);
	if (ISSET(flags, SLAB_TYPESAFE_BY_RCU))
		pcflags |= PR_PSERIALIZE;

	kc = kmem_alloc(sizeof(*kc), KM_SLEEP);
	kc->kc_pool_cache = pool_cache_init(size, align, 0, pcflags, name, NULL, IPL_VM,
	    &kmem_cache_ctor, (ctor != NULL || dtor != NULL) ? &drm618_kmem_cache_dtor : NULL, kc);
	kc->kc_size = size;
	kc->kc_ctor = ctor;
	kc->kc_dtor = dtor;
	return kc;
}

static inline struct kmem_cache *
kmem_cache_create(const char *name, size_t size, size_t align, unsigned long flags, void (*ctor)(void *))
{

	return kmem_cache_create_dtor(name, size, align, flags, ctor, NULL);
}

static inline void
kmem_cache_free(struct kmem_cache *kc, void *ptr)
{

	if (ptr != NULL && kc->kc_ctor == NULL)
		lockdebug_mem_forget(__func__, __LINE__, ptr, kc->kc_size);
	drm618_shared_kmem_cache_free(kc, ptr);
}

#endif
