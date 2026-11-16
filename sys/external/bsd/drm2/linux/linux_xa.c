/*	$NetBSD: linux_xa.c,v 1.4 2024/05/22 15:59:25 riastradh Exp $	*/

/*-
 * Copyright (c) 2021 The NetBSD Foundation, Inc.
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

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: linux_xa.c,v 1.4 2024/05/22 15:59:25 riastradh Exp $");

/*
 * This is a lame-o implementation of the Linux xarray data type, which
 * implements a map from 64-bit integers to pointers.  The operations
 * it supports are designed to be implemented by a radix tree, but
 * NetBSD's radixtree(9) doesn't quite support them all, and it's a bit
 * of work to implement them, so this just uses a red/black tree
 * instead at the cost of some performance in certain types of lookups
 * (and negative-lookups -- finding a free key).
 */

#include <sys/atomic.h>
#include <sys/rbtree.h>

#include <linux/xarray.h>

struct node {
	struct rb_node	n_rb;
	uint64_t	n_key;
	void		*n_datum;
};

static int
compare_nodes(void *cookie, const void *va, const void *vb)
{
	const struct node *a = va, *b = vb;

	if (a->n_key < b->n_key)
		return -1;
	if (a->n_key > b->n_key)
		return +1;
	return 0;
}

static int
compare_node_key(void *cookie, const void *vn, const void *vk)
{
	const struct node *n = vn;
	const uint64_t *k = vk;

	if (n->n_key < *k)
		return -1;
	if (n->n_key > *k)
		return +1;
	return 0;
}

static const rb_tree_ops_t xa_rb_ops = {
	.rbto_compare_nodes = compare_nodes,
	.rbto_compare_key = compare_node_key,
	.rbto_node_offset = offsetof(struct node, n_rb),
};

const struct xa_limit xa_limit_32b = { .min = 0, .max = UINT32_MAX };

void
xa_init_flags(struct xarray *xa, gfp_t gfp)
{

	mutex_init(&xa->xa_lock, MUTEX_DEFAULT, IPL_VM);
	xa->xa_owner = NULL;
	rb_tree_init(&xa->xa_tree, &xa_rb_ops);
	xa->xa_gfp = gfp & ~XA_FLAGS_ALLOC;
	xa->xa_isalloc = (gfp & XA_FLAGS_ALLOC) != 0;
}

void
xa_destroy(struct xarray *xa)
{
	struct node *n;

	/*
	 * Linux allows xa to remain populated on destruction; it is
	 * our job to free any internal node structures.
	 */
	while ((n = RB_TREE_MIN(&xa->xa_tree)) != NULL) {
		rb_tree_remove_node(&xa->xa_tree, n);
		kmem_free(n, sizeof(*n));
	}
	mutex_destroy(&xa->xa_lock);
}

void *
xa_load(struct xarray *xa, unsigned long key)
{
	const uint64_t key64 = key;
	struct node *n;

	/* XXX pserialize */
	if (xa->xa_owner == curcpu()) {	/* the caller holds xa_lock */
		n = rb_tree_find_node(&xa->xa_tree, &key64);
	} else {
		mutex_enter(&xa->xa_lock);
		n = rb_tree_find_node(&xa->xa_tree, &key64);
		mutex_exit(&xa->xa_lock);
	}

	return n ? n->n_datum : NULL;
}

void *
xa_store(struct xarray *xa, unsigned long key, void *datum, gfp_t gfp)
{
	struct node *n, *collision, *recollision;
	void *old = NULL;

	/*
	 * As in Linux, storing NULL erases the entry and returns the old one;
	 * in an allocating array the entry stays (as NULL) and the index
	 * stays taken until xa_erase (drm_minor_unregister relies on it: the
	 * index of a device that is gone but still referenced must not go to
	 * the next device).
	 */
	if (datum == NULL && !xa->xa_isalloc)
		return xa_erase(xa, key);

	KASSERT(((uintptr_t)datum & 0x3) == 0);

	n = kmem_zalloc(sizeof(*n), gfp & __GFP_WAIT ? KM_SLEEP : KM_NOSLEEP);
	if (n == NULL)
		return XA_ERROR(-ENOMEM);
	n->n_key = key;
	n->n_datum = datum;

	mutex_enter(&xa->xa_lock);
	collision = rb_tree_insert_node(&xa->xa_tree, n);
	if (collision != n) {
		/* The key is stored already: n was not inserted; take the old node out and put n in its place. */
		rb_tree_remove_node(&xa->xa_tree, collision);
		recollision = rb_tree_insert_node(&xa->xa_tree, n);
		KASSERT(recollision == n);
	}
	mutex_exit(&xa->xa_lock);

	/* Linux: the entry that was there before (NULL if none). */
	if (collision != n) {
		old = collision->n_datum;
		kmem_free(collision, sizeof(*collision));
	}
	return old;
}

bool
xa_empty(struct xarray *xa)
{
	bool empty;

	if (xa->xa_owner == curcpu()) {	/* the caller holds xa_lock */
		empty = RB_TREE_MIN(&xa->xa_tree) == NULL;
	} else {
		mutex_enter(&xa->xa_lock);
		empty = RB_TREE_MIN(&xa->xa_tree) == NULL;
		mutex_exit(&xa->xa_lock);
	}
	return empty;
}

int
xa_alloc(struct xarray *xa, uint32_t *idp, void *datum, struct xa_limit limit,
    gfp_t gfp)
{
	/* as in Linux, an array that was not set up for allocation has no free indexes to hand out */
	if (!xa->xa_isalloc) {
		printf("xa_alloc: the array was not initialised with XA_FLAGS_ALLOC\n");
		return -EINVAL;
	}

	uint64_t key64 = limit.min;
	struct node *n, *n1, *collision __diagused;
	int error;

	/* the limit is inclusive in Linux: XA_LIMIT(n, n) allows the one id n */
	/* an empty range has no id (Linux: -EBUSY) */
	if (limit.min > limit.max)
		return -EBUSY;

	n = kmem_zalloc(sizeof(*n), gfp & __GFP_WAIT ? KM_SLEEP : KM_NOSLEEP);
	if (n == NULL)
		return -ENOMEM;
	n->n_datum = datum;

	mutex_enter(&xa->xa_lock);
	while ((n1 = rb_tree_find_node_geq(&xa->xa_tree, &key64)) != NULL &&
	    n1->n_key == key64) {
		if (key64 == limit.max) {
			error = -EBUSY;
			goto out;
		}
		KASSERT(key64 < UINT32_MAX);
		key64++;
	}
	/* Found a hole -- insert in it.  */
	KASSERT(n1 == NULL || n1->n_key > key64);
	n->n_key = key64;
	collision = rb_tree_insert_node(&xa->xa_tree, n);
	KASSERT(collision == n);
	error = 0;
out:	mutex_exit(&xa->xa_lock);

	if (error)
		return error;
	*idp = key64;
	return 0;
}

void *
xa_find(struct xarray *xa, unsigned long *startp, unsigned long max,
    unsigned tagmask)
{
	uint64_t key64 = *startp;
	struct node *n = NULL;

	KASSERT(tagmask == -1);	/* not yet supported */

	/* an entry that holds NULL (a reserved index) is not found */
	if (xa->xa_owner == curcpu()) {	/* the caller holds xa_lock */
		n = rb_tree_find_node_geq(&xa->xa_tree, &key64);
		while (n != NULL && n->n_datum == NULL)
			n = rb_tree_iterate(&xa->xa_tree, n, RB_DIR_RIGHT);
	} else {
		mutex_enter(&xa->xa_lock);
		n = rb_tree_find_node_geq(&xa->xa_tree, &key64);
		while (n != NULL && n->n_datum == NULL)
			n = rb_tree_iterate(&xa->xa_tree, n, RB_DIR_RIGHT);
		mutex_exit(&xa->xa_lock);
	}

	if (n == NULL || n->n_key > max)
		return NULL;

	*startp = n->n_key;
	return n->n_datum;
}

void *
xa_find_after(struct xarray *xa, unsigned long *startp, unsigned long max,
    unsigned tagmask)
{
	unsigned long start;
	void *found;

	/* the range is inclusive: the entry at max is found */
	if (*startp >= max)
		return NULL;
	start = *startp + 1;
	found = xa_find(xa, &start, max, tagmask);
	if (found)
		*startp = start;
	return found;
}

void *
xa_erase(struct xarray *xa, unsigned long key)
{
	uint64_t key64 = key;
	struct node *n;
	void *datum = NULL;

	mutex_enter(&xa->xa_lock);
	n = rb_tree_find_node(&xa->xa_tree, &key64);
	if (n)
		rb_tree_remove_node(&xa->xa_tree, n);
	mutex_exit(&xa->xa_lock);

	if (n) {
		datum = n->n_datum;
		kmem_free(n, sizeof(*n));
	}
	return datum;
}

/*
 * The forms for a caller that holds the lock (xa_lock, xa_lock_irqsave): the same store and erase without the lock
 * taken here.  Nodes come from kmem_intr_* with KM_NOSLEEP and go back to it: the lock is a spin mutex, and
 * Linux's __xa_store would drop it to allocate with a gfp that waits, which this one does not.  A call
 * without the lock held is refused (an error, NULL for the erase), and said once.
 */
unsigned linux_xa_unheld_said;		/* the functions that have said so (read by the checks) */

static bool
xa_held(struct xarray *xa, const char *fn, volatile unsigned *said)
{

	if (xa->xa_owner == curcpu())
		return true;
	if (atomic_swap_uint(said, 1) == 0) {
		atomic_inc_uint(&linux_xa_unheld_said);
		printf("%s: the lock of the array is not held, nothing done\n", fn);
	}
	return false;
}

void *
__xa_erase(struct xarray *xa, unsigned long key)
{
	uint64_t key64 = key;
	struct node *n;
	void *datum = NULL;
	static volatile unsigned said;

	if (!xa_held(xa, __func__, &said))
		return NULL;
	n = rb_tree_find_node(&xa->xa_tree, &key64);
	if (n != NULL) {
		rb_tree_remove_node(&xa->xa_tree, n);
		datum = n->n_datum;
		kmem_intr_free(n, sizeof(*n));
	}
	return datum;
}

void *
__xa_store(struct xarray *xa, unsigned long key, void *datum, gfp_t gfp __unused)
{
	struct node *n, *collision, *recollision;
	void *old = NULL;
	static volatile unsigned said;

	if (!xa_held(xa, __func__, &said))
		return XA_ERROR(-EINVAL);
	if (((uintptr_t)datum & 0x3) != 0)
		return XA_ERROR(-EINVAL);
	if (datum == NULL && !xa->xa_isalloc)
		return __xa_erase(xa, key);
	n = kmem_intr_zalloc(sizeof(*n), KM_NOSLEEP);
	if (n == NULL)
		return XA_ERROR(-ENOMEM);
	n->n_key = key;
	n->n_datum = datum;
	collision = rb_tree_insert_node(&xa->xa_tree, n);
	if (collision != n) {
		rb_tree_remove_node(&xa->xa_tree, collision);
		recollision = rb_tree_insert_node(&xa->xa_tree, n);
		KASSERT(recollision == n);
		old = collision->n_datum;
		kmem_intr_free(collision, sizeof(*collision));
	}
	return old;
}
