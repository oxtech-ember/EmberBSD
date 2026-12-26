/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD, AI-assisted. Run the kernel's waiting page allocations
 * on a model of one segment with a pagedaemon and a clock. A request that
 * cannot be satisfied must not keep the free memory of the others, and a
 * large one must give up.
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
#include <stdlib.h>
#include <string.h>

#define PAGES		1024
#define NCOLORS		1
#define PAGE_SHIFT	12
#define PAGE_SIZE	(1UL << PAGE_SHIFT)
#define atop(x)		((x) >> PAGE_SHIFT)
#define ptoa(x)		((paddr_t)(x) << PAGE_SHIFT)
#define VM_NFREELIST	1
#define VM_PSTRAT_BIGFIRST 2
#define VM_PHYSSEG_STRAT 1
#define ulmax(x,y)	((unsigned long)(x) > (unsigned long)(y) ? (x) : (y))
#define ulmin(x,y)	((unsigned long)(x) < (unsigned long)(y) ? (x) : (y))
#define MIN(x,y)	((x) < (y) ? (x) : (y))
#define MAX(x,y)	((x) > (y) ? (x) : (y))
#define roundup2(x, n)	(((x) + (n) - 1) & ~((paddr_t)(n) - 1))
#define KASSERT(x)	assert(x)
#define KDASSERT(x)	assert(x)
#define KASSERTMSG(x, ...) assert(x)
#define STAT_INCR(v)	((void)0)
#define STAT_DECR(v)	((void)0)

#define PG_FREE		1U
#define PG_PGLCA	2U

typedef unsigned long paddr_t;
typedef int uvm_physseg_t;

struct vm_page {
	unsigned flags;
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
} uvmexp = { NCOLORS, 1, 5, 32 };
#define FREETARG	48
#define RESERVE		6

struct evcnt { unsigned long ev_count; };
static struct evcnt uvm_contig_ev_aggrruns, uvm_contig_ev_aggrpages;
static int uvm_pglistalloc_contig_lock, locked, contig_locked;

static struct vm_page pages[PAGES];
/* Who holds a page that is not free: the pagedaemon can take some back. */
static bool evictable[PAGES];
static unsigned long hints[1];
static int nfree;

/* The clock and the pagedaemon. */
static int ticks, waits, pauses, per_wait, pass_ticks;
static int lowest, unpin_at, unpin_page, searches, unlocks;

#define hz			100
#define mstohz(ms)		((ms) / 10)
#define getticks()		ticks

#define VM_PAGE_TO_PHYS(pg)	((pg)->pa)
#define VM_PAGE_IS_FREE(pg)	((pg)->flags & PG_FREE)

#define uvm_physseg_get_first()		0
#define uvm_physseg_get_next(s)		((s) + 1)
#define uvm_physseg_valid_p(s)		((s) == 0)
#define uvm_physseg_find(p, o)		(*(o) = (p), 0)
#define uvm_physseg_get_free_list(s)	0
#define uvm_physseg_get_start(s)	((unsigned long)(s))
#define uvm_physseg_get_avail_start(s)	0UL
#define uvm_physseg_get_end(s)		((unsigned long)PAGES)
#define uvm_physseg_get_avail_end(s)	((unsigned long)PAGES)
#define uvm_physseg_get_start_hint(s)	hints[s]
#define uvm_physseg_set_start_hint(s,v)	(hints[s] = (v))
#define uvm_physseg_get_pg(s,i)		(&pages[(i)])
#define uvm_wait_prepare()		0
#define uvm_wait(w, t)			((void)(w), (void)(t), daemon_pass())
#define kpause(w, i, t, m)		((void)(w), pauses++, ticks += (t))
#define uvm_kick_pdaemon()		((void)0)
#define uvm_reclaimable()		true
#define uvm_availmem(x)			((void)(x), nfree)
#define uvm_pgfl_lock()			(assert(locked == 0), searches++, locked++)
#define uvm_pgfl_unlock()		(assert(locked == 1), locked--)
#define mutex_enter(m)			((void)(m), assert(contig_locked++ == 0))
#define mutex_exit(m)			((void)(m), unlocks++, assert(--contig_locked == 0))

static void
take(struct vm_page *pg)
{

	assert(pg->flags == PG_FREE);
	LIST_REMOVE(pg, pageq.list);
	pg->flags = 0;
	nfree--;
}

static void
uvm_pagefree(struct vm_page *pg)
{

	assert(pg->flags == 0);
	pg->flags = PG_FREE;
	nfree++;
	LIST_INSERT_HEAD(&bucket.pgb_colors[0], pg, pageq.list);
}

/* A page for the caller, as for a user thread: not from the reserve. */
static struct vm_page *
uvm_pagealloc(void *obj, long off, void *anon, int flags)
{
	struct vm_page *pg = LIST_FIRST(&bucket.pgb_colors[0]);

	(void)obj, (void)off, (void)anon, (void)flags;
	if (nfree <= uvmexp.reserve_kernel || pg == NULL)
		return NULL;
	take(pg);
	return pg;
}

static void
uvm_pglist_add(struct vm_page *pg, struct pglist *rlist)
{

	assert(locked == 1);
	take(pg);
	TAILQ_INSERT_TAIL(rlist, pg, pageq.queue);
}

static void
uvm_pglistfree(struct pglist *list)
{
	struct vm_page *pg;

	while ((pg = TAILQ_FIRST(list)) != NULL) {
		TAILQ_REMOVE(list, pg, pageq.queue);
		uvm_pagefree(pg);
	}
}

static void
daemon_pass(void)
{
	int i, n = per_wait;

	assert(locked == 0);
	/* The waiter left this much to the others. */
	if (nfree < lowest)
		lowest = nfree;
	ticks += pass_ticks;
	if (++waits > 100000) {
		puts("the request never ends");
		exit(1);
	}
	for (i = 0; i < PAGES && n > 0 && nfree < FREETARG; i++) {
		if (!evictable[i])
			continue;
		evictable[i] = false;
		uvm_pagefree(&pages[i]);
		n--;
	}
	if (unpin_at != 0 && ticks >= unpin_at) {
		uvm_pagefree(&pages[unpin_page]);
		unpin_at = 0;
	}
}

#include "functions.h"

/* All pages free, except those that the callback takes. */
static void
reset(int (*owner)(int))
{
	int i;

	memset(pages, 0, sizeof(pages));
	memset(evictable, 0, sizeof(evictable));
	LIST_INIT(&bucket.pgb_colors[0]);
	hints[0] = 0;
	nfree = 0;
	ticks = 1000;
	waits = pauses = unpin_at = searches = unlocks = 0;
	per_wait = 8;
	pass_ticks = 1;
	lowest = PAGES;
	for (i = PAGES - 1; i >= 0; i--) {
		pages[i].pa = ptoa(i);
		switch (owner(i)) {
		case 0:
			uvm_pagefree(&pages[i]);
			break;
		case 2:
			evictable[i] = true;
			break;
		}
	}
}

static int
pinned_16th(int i)
{

	return i % 16 == 0;
}

static int
pinned_4th(int i)
{

	return i % 4 == 0;
}

/* No run of 16 pages, and almost all the rest can be freed. */
static int
pinned_but_evictable(int i)
{

	return i % 16 == 0 ? 1 : i < 40 ? 0 : 2;
}

/* Almost all memory in use, and the pagedaemon can free all of it. */
static int
used(int i)
{

	return i < 40 ? 0 : 2;
}

static int
all_pinned_but_100(int i)
{

	return i < 100 ? 0 : 1;
}

static void
check_released(int before)
{
	int i;

	assert(nfree == before);
	assert(contig_locked == 0 && locked == 0);
	for (i = 0; i < PAGES; i++)
		assert((pages[i].flags & PG_PGLCA) == 0);
}

static bool waited;

static int
contig(int n, struct pglist *list)
{

	waited = false;
	TAILQ_INIT(list);
	return uvm_pglistalloc_contig_aggressive(n, 0, ptoa(PAGES), PAGE_SIZE,
	    0, list, &waited);
}

static int
simple(int n, struct pglist *list)
{

	TAILQ_INIT(list);
	return uvm_pglistalloc_simple(n, 0, ptoa(PAGES), list, 1);
}

static void
check_run(const struct pglist *list, int n)
{
	const struct vm_page *pg, *prev = NULL;
	int got = 0;

	TAILQ_FOREACH(pg, list, pageq.queue) {
		assert((pg->flags & (PG_FREE | PG_PGLCA)) == 0);
		assert(prev == NULL || pg->pa == prev->pa + PAGE_SIZE);
		prev = pg;
		got++;
	}
	assert(got == n);
}

int
main(void)
{
	struct pglist list;
	int before, start;

	(void)uvm;

	/* No run of 64 pages: give up after the limit, keep the floor. */
	reset(pinned_16th);
	before = nfree;
	start = ticks;
	assert(contig(64, &list) == ENOMEM && TAILQ_EMPTY(&list));
	assert(ticks - start >= 60 * hz && ticks - start < 61 * hz);
	assert(waited && lowest >= uvmexp.freemin && pauses > 0);
	/* At most one search of all pages in 50 ms, and one lock period. */
	assert(searches <= (ticks - start) / (hz / 20) + 2 && unlocks == 1);
	check_released(before);

	/* Pages keep coming with each tick: the searches stay apart. */
	reset(pinned_but_evictable);
	before = nfree;
	per_wait = 1;
	start = ticks;
	assert(contig(64, &list) == ENOMEM);
	assert(searches <= (ticks - start) / (hz / 20) + 2);

	/* The pagedaemon frees memory: the run comes. */
	reset(used);
	assert(contig(64, &list) == 0);
	check_run(&list, 64);
	assert(lowest >= RESERVE);
	uvm_pglistfree(&list);

	/* A small request waits past the limit, until its run exists. */
	reset(pinned_4th);
	unpin_at = ticks + 150 * hz;
	unpin_page = 512;
	start = ticks;
	assert(contig(4, &list) == 0 && waited);
	check_run(&list, 4);
	assert(ticks - start >= 150 * hz && lowest >= uvmexp.freemin);
	/* It gave the search lock to others every 60 seconds. */
	assert(unlocks >= 3);

	/* Not enough memory for a list of pages: give up, give it back. */
	reset(all_pinned_but_100);
	before = nfree;
	start = ticks;
	assert(simple(200, &list) == ENOMEM && TAILQ_EMPTY(&list));
	assert(ticks - start >= 10 * hz && ticks - start < 11 * hz);
	assert(lowest >= uvmexp.freemin);
	check_released(before);

	/* One new page starts the limit again. */
	reset(used);
	before = nfree + 1;
	per_wait = 0;
	evictable[40] = false;
	unpin_page = 40;
	unpin_at = ticks + 8 * hz;
	start = ticks;
	assert(simple(50, &list) == ENOMEM);
	assert(ticks - start >= 18 * hz && ticks - start < 19 * hz);
	check_released(before);

	/* Slow progress for longer than the limit ends well. */
	reset(used);
	per_wait = 1;
	pass_ticks = 2;
	start = ticks;
	assert(simple(1000, &list) == 0);
	assert(ticks - start > 15 * hz && lowest >= RESERVE);
	uvm_pglistfree(&list);

	/*
	 * A large list that fits in free memory but not in its address
	 * window leaves the floor while it waits.
	 */
	reset(used);
	before = nfree;
	/* 500 pages are free, the window of 480 pages has 480 of them. */
	for (start = 40; start < 500; start++) {
		evictable[start] = false;
		uvm_pagefree(&pages[start]);
		before++;
	}
	per_wait = 0;
	TAILQ_INIT(&list);
	assert(uvm_pglistalloc_simple(490, 0, ptoa(480), &list, 1) == ENOMEM);
	assert(lowest >= uvmexp.freemin);
	check_released(before);

	/* A request that fits does not wait. */
	reset(all_pinned_but_100);
	assert(simple(90, &list) == 0 && waits == 0);
	uvm_pglistfree(&list);

	puts("UVM waiting page allocation passed");
	return 0;
}
