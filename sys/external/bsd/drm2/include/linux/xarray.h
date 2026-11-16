/*	$NetBSD: xarray.h,v 1.9 2021/12/19 12:05:25 riastradh Exp $	*/

/*-
 * Copyright (c) 2020 The NetBSD Foundation, Inc.
 * All rights reserved.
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

#ifndef	_LINUX_XARRAY_H_
#define	_LINUX_XARRAY_H_

#include <sys/rbtree.h>

#include <linux/slab.h>

struct xarray;
struct xa_limit;

struct xa_limit {
	uint32_t	max;
	uint32_t	min;
};

struct xarray {
	kmutex_t		xa_lock;
	struct cpu_info		*xa_owner;	/* the cpu that holds xa_lock (a spin mutex), or NULL */
	struct rb_tree		xa_tree;
	gfp_t			xa_gfp;
	bool			xa_isalloc;	/* XA_FLAGS_ALLOC */
};

#define	xa_for_each(XA, INDEX, ENTRY)					      \
	for ((INDEX) = 0, (ENTRY) = xa_find((XA), &(INDEX), ULONG_MAX, -1);   \
		(ENTRY) != NULL;					      \
		(ENTRY) = xa_find_after((XA), &(INDEX), ULONG_MAX, -1))

/* A range of ids for xa_alloc: [min, max]. */
#define	XA_LIMIT(MIN, MAX)	((struct xa_limit){ .min = (MIN), .max = (MAX) })

#define	XA_ERROR(error)	((void *)(((uintptr_t)error << 2) | 2))

static inline int
xa_err(void *cookie)
{

	if (((uintptr_t)cookie & 3) != 2)
		return 0;

	return (uintptr_t)cookie >> 2;
}

static inline bool
xa_is_err(const void *entry)
{

	return xa_err(__UNCONST(entry)) != 0;
}

/*
 * An allocating array (xa_alloc): storing NULL there keeps the index taken,
 * as in Linux; in another array it erases the entry.  A flag of xa_init_flags,
 * apart from the bits of gfp_t.
 */
#define	XA_FLAGS_ALLOC	__BIT(30)

/*
 * Locking of the tree by the caller.  The readers (xa_load, xa_find,
 * xa_find_after) work with the lock held by the caller, as in Linux, where they
 * are lockless: the owner field says that the lock is held by this cpu.
 * xa_lock is an IPL_VM spin mutex
 * (see xa_init_flags), so the _irq, _bh and _irqsave forms are the same
 * operation; flags is only set so that callers do not use it uninitialised.
 */
#define	xa_lock(XA)		do {					      \
	mutex_enter(&(XA)->xa_lock);					      \
	(XA)->xa_owner = curcpu();					      \
} while (0)
#define	xa_unlock(XA)		do {					      \
	(XA)->xa_owner = NULL;						      \
	mutex_exit(&(XA)->xa_lock);					      \
} while (0)
#define	xa_lock_irq(XA)		xa_lock(XA)
#define	xa_unlock_irq(XA)	xa_unlock(XA)
#define	xa_lock_bh(XA)		xa_lock(XA)
#define	xa_unlock_bh(XA)	xa_unlock(XA)
#define	xa_lock_irqsave(XA, FLAGS) do {					      \
	(FLAGS) = 0;							      \
	xa_lock(XA);							      \
} while (0)
#define	xa_unlock_irqrestore(XA, FLAGS) do {				      \
	(void)(FLAGS);							      \
	xa_unlock(XA);							      \
} while (0)

#define	__xa_erase	linux___xa_erase
#define	__xa_store	linux___xa_store
#define	xa_alloc	linux_xa_alloc
#define	xa_destroy	linux_xa_destroy
#define	xa_erase	linux_xa_erase
#define	xa_find		linux_xa_find
#define	xa_find_after	linux_xa_find_after
#define	xa_init_flags	linux_xa_init_flags
#define	xa_limit_32b	linux_xa_limit_32b
#define	xa_load		linux_xa_load
#define	xa_store	linux_xa_store

void	xa_init_flags(struct xarray *, gfp_t);
void	xa_destroy(struct xarray *);

void *	xa_load(struct xarray *, unsigned long);
void *	xa_store(struct xarray *, unsigned long, void *, gfp_t);
void *	xa_erase(struct xarray *, unsigned long);
/* the caller holds xa_lock; the entry that was there comes back, XA_ERROR(-ENOMEM) when no node */
void *	__xa_erase(struct xarray *, unsigned long);
void *	__xa_store(struct xarray *, unsigned long, void *, gfp_t);

int	xa_alloc(struct xarray *, uint32_t *, void *, struct xa_limit, gfp_t);
void *	xa_find(struct xarray *, unsigned long *, unsigned long, unsigned);
void *	xa_find_after(struct xarray *, unsigned long *, unsigned long,
	    unsigned);

extern const struct xa_limit xa_limit_32b;

/* True if nothing is stored: an index that is reserved (NULL stored in an allocating array) is not nothing. */
#define	xa_empty	linux_xa_empty
bool	xa_empty(struct xarray *);

#endif	/* _LINUX_XARRAY_H_ */
