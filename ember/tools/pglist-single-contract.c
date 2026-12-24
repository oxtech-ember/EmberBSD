/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD, AI-assisted. Run the kernel's unconstrained page
 * allocator on a model with a full first segment, and count the pages it
 * looks at.
 */
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <sys/queue.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PAGES		8192	/* two segments of 4096 */
#define SEGPAGES	4096
#define NCOLORS		4
#define PAGE_SHIFT	12
#define PAGE_SIZE	(1UL << PAGE_SHIFT)
#define atop(x)		((x) >> PAGE_SHIFT)
#define VM_NFREELIST	1
#define VM_PSTRAT_BIGFIRST 2
#define VM_PHYSSEG_STRAT 1
#define ulmax(x,y)	((unsigned long)(x) > (unsigned long)(y) ? (x) : (y))
#define ulmin(x,y)	((unsigned long)(x) < (unsigned long)(y) ? (x) : (y))
#define KASSERT(x)	assert(x)
#define KASSERTMSG(x, ...) assert(x)

typedef unsigned long paddr_t;
typedef int uvm_physseg_t;

struct vm_page {
	bool free;
	paddr_t pa;
	struct { LIST_ENTRY(vm_page) list; TAILQ_ENTRY(vm_page) queue; } pageq;
};
LIST_HEAD(pgflist, vm_page);
TAILQ_HEAD(pglist, vm_page);
struct pgflbucket { struct pgflist pgb_colors[NCOLORS]; };

static struct pgflbucket bucket;
static struct {
	struct { struct pgflbucket *pgfl_buckets[1]; } page_free[1];
	int bucketcount;
} uvm = { { { { &bucket } } }, 1 };
static struct {
	int ncolors, reserve_pagedaemon, reserve_kernel, freemin;
} uvmexp = { NCOLORS, 0, 0, 0 };

static struct vm_page pages[PAGES];
static unsigned long hints[2];
static unsigned long looked;
static int nfree, locked;

#define VM_PAGE_TO_PHYS(pg)	(looked++, (pg)->pa)
#define VM_PAGE_IS_FREE(pg)	(looked++, (pg)->free)

#define uvm_physseg_get_first()		0
#define uvm_physseg_get_next(s)		((s) + 1)
#define uvm_physseg_valid_p(s)		((s) >= 0 && (s) < 2)
#define uvm_physseg_get_free_list(s)	0
#define uvm_physseg_get_start(s)	((unsigned long)(s) * SEGPAGES)
#define uvm_physseg_get_avail_start(s)	uvm_physseg_get_start(s)
#define uvm_physseg_get_end(s)		(uvm_physseg_get_start(s) + SEGPAGES)
#define uvm_physseg_get_avail_end(s)	uvm_physseg_get_end(s)
#define uvm_physseg_get_start_hint(s)	hints[s]
#define uvm_physseg_set_start_hint(s,v)	(hints[s] = (v))
#define uvm_physseg_get_pg(s,i)		(&pages[uvm_physseg_get_start(s) + (i)])
#define uvm_wait_prepare()		0
#define uvm_wait(w, t)			((void)(w), (void)(t), assert(!"slept"))
/* No request of this contract waits. */
#define hz				100
#define mstohz(ms)			((ms) / 10)
#define getticks()			0
#define kpause(w, i, t, m)		((void)(w), assert(!"slept"), 0)
#define MIN(x,y)			((x) < (y) ? (x) : (y))
#define MAX(x,y)			((x) > (y) ? (x) : (y))
#define STAT_DECR(v)			((void)0)
#define uvm_pagefree(pg)		release(pg)
#define uvm_kick_pdaemon()		((void)0)
#define uvm_availmem(x)			((void)(x), nfree)
#define uvm_pgfl_lock()			(assert(locked == 0), locked++)
#define uvm_pgfl_unlock()		(assert(locked == 1), locked--)

static void
uvm_pglist_add(struct vm_page *pg, struct pglist *rlist)
{

	assert(locked == 1 && pg->free);
	LIST_REMOVE(pg, pageq.list);
	pg->free = false;
	nfree--;
	TAILQ_INSERT_TAIL(rlist, pg, pageq.queue);
}

static void release(struct vm_page *);

static void
release(struct vm_page *pg)
{

	assert(!pg->free);
	pg->free = true;
	nfree++;
	LIST_INSERT_HEAD(&bucket.pgb_colors[(pg - pages) % NCOLORS], pg,
	    pageq.list);
}

static void
uvm_pglistfree(struct pglist *list)
{
	struct vm_page *pg;

	while ((pg = TAILQ_FIRST(list)) != NULL) {
		TAILQ_REMOVE(list, pg, pageq.queue);
		release(pg);
	}
}

#include "functions.h"

static void
reset(void)
{
	int i;

	memset(pages, 0, sizeof(pages));
	for (i = 0; i < NCOLORS; i++)
		LIST_INIT(&bucket.pgb_colors[i]);
	for (i = 0; i < PAGES; i++)
		pages[i].pa = (paddr_t)i * PAGE_SIZE;
	hints[0] = hints[1] = 0;
	nfree = 0;
}

static struct vm_page *
alloc_one(paddr_t low, paddr_t high)
{
	struct pglist list = TAILQ_HEAD_INITIALIZER(list);
	int error;

	error = uvm_pglistalloc_simple(1, low, high, &list, 0);
	assert(error == 0 && TAILQ_NEXT(TAILQ_FIRST(&list), pageq.queue) == NULL);
	return TAILQ_FIRST(&list);
}

int
main(void)
{
	struct pglist list = TAILQ_HEAD_INITIALIZER(list);
	struct vm_page *pg;
	unsigned long most;
	int i;

	(void)uvm;		/* only the free list walk reads it */

	/* A full first segment; one page allocated and freed again. */
	reset();
	release(&pages[SEGPAGES + 17]);
	most = 0;
	for (i = 0; i < 100; i++) {
		looked = 0;
		pg = alloc_one(0, PAGES * PAGE_SIZE);
		assert(pg == &pages[SEGPAGES + 17]);
		if (looked > most)
			most = looked;
		release(pg);
	}
	if (most > 16) {
		printf("one page: %lu pages looked at\n", most);
		return 1;
	}

	/*
	 * A narrow window: more free pages outside it than the free list
	 * walk accepts, ahead of the only page inside it.
	 */
	reset();
	release(&pages[100]);
	for (i = SEGPAGES; i < SEGPAGES + 2048; i++)
		release(&pages[i]);
	pg = alloc_one(0, SEGPAGES * PAGE_SIZE);
	assert(pg == &pages[100]);

	/* Nothing in the window: fail without pages. */
	assert(uvm_pglistalloc_simple(1, 0, SEGPAGES * PAGE_SIZE, &list,
	    0) == ENOMEM);
	assert(TAILQ_EMPTY(&list) && locked == 0);

	/* A larger request keeps the address order of the array walk. */
	reset();
	for (i = 6; i > 0; i--)
		release(&pages[200 + i]);
	release(&pages[50]);
	assert(uvm_pglistalloc_simple(3, 0, PAGES * PAGE_SIZE, &list, 0) == 0);
	pg = TAILQ_FIRST(&list);
	assert(pg == &pages[50]);
	pg = TAILQ_NEXT(pg, pageq.queue);
	assert(pg == &pages[201]);
	assert(TAILQ_NEXT(pg, pageq.queue) == &pages[202]);

	puts("UVM single page allocation passed");
	return 0;
}
