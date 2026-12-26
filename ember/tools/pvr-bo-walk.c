/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Origin: EmberBSD, AI-assisted.  Physical memory for the PowerVR BO
 * contract: the kernel page allocator on one segment whose free pages come
 * in short runs.  It counts the pages that each request looks at.
 */
#ifdef NDEBUG
#error "This test requires assertions"
#endif
#include <sys/queue.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "pvr-bo-walk.h"

#define NCOLORS		1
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
#define round_page(x)	roundup2((paddr_t)(x), PAGE_SIZE)
#define KASSERT(x)	assert(x)
#define KDASSERT(x)	assert(x)
#define KASSERTMSG(x, ...) assert(x)
#define STAT_INCR(v)	((void)0)
#define STAT_DECR(v)	((void)0)

#define PG_FREE		1U
#define PG_PGLCA	2U

typedef unsigned long paddr_t;
typedef unsigned long psize_t;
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
	int ncolors, reserve_pagedaemon, reserve_kernel, freemin, npages, wired;
} uvmexp = { NCOLORS, 0, 0, 0, 0, 0 };

static struct vm_page *pages;
static unsigned long npages, hints[1], looked;
static int nfree, locked;

#define VM_PAGE_TO_PHYS(pg)	((pg)->pa)
#define VM_PAGE_IS_FREE(pg)	(looked++, (pg)->flags & PG_FREE)

#define uvm_physseg_get_first()		0
#define uvm_physseg_get_next(s)		((s) + 1)
#define uvm_physseg_valid_p(s)		((s) == 0)
#define uvm_physseg_find(p, o)		(*(o) = (p), 0)
#define uvm_physseg_get_free_list(s)	0
#define uvm_physseg_get_start(s)	((unsigned long)(s))
#define uvm_physseg_get_avail_start(s)	0UL
#define uvm_physseg_get_end(s)		(npages)
#define uvm_physseg_get_avail_end(s)	(npages)
#define uvm_physseg_get_start_hint(s)	hints[s]
#define uvm_physseg_set_start_hint(s,v)	(hints[s] = (v))
#define uvm_physseg_get_pg(s,i)		(&pages[(i)])

/* The PowerVR driver never waits in the allocator. */
#define hz			100
#define mstohz(ms)		((ms) / 10)
#define getticks()		0
#define uvm_wait_prepare()	0
#define uvm_wait(w, t)		((void)(w), (void)(t), assert(!"slept"))
#define kpause(w, i, t, m)	((void)(w), assert(!"slept"), 0)
#define uvm_kick_pdaemon()	((void)0)
#define uvm_availmem(x)		((void)(x), nfree)
#define uvm_pgfl_lock()		(assert(locked == 0), locked++)
#define uvm_pgfl_unlock()	(assert(locked == 1), locked--)
#define uvm_pgflcache_pause()	((void)0)
#define uvm_pgflcache_resume()	((void)0)
#define cpu_intr_p()		false
#define cpu_softintr_p()	false
#define SDT_PROBE3(p, m, f, n, a, b, c)	((void)0)
#define SDT_PROBE4(p, m, f, n, a, b, c, d) ((void)(a), (void)(b), (void)(c), (void)(d))
#define nanouptime(ts)		(*(ts) = (struct timespec){ 0, 0 })
#ifndef timespecsub
#define timespecsub(a, b, r)	((r)->tv_sec = (a)->tv_sec - (b)->tv_sec, \
	(r)->tv_nsec = (a)->tv_nsec - (b)->tv_nsec)
#endif
static void
uvm_contig_account(int num, int error, int path, uint64_t ns, int waitok,
    bool waited)
{

	assert(num > 0 && ns == 0);
	assert(!waitok && !waited);
	assert((error == 0) == (path != 0));
}

static void
uvm_pglist_add(struct vm_page *pg, struct pglist *rlist)
{

	assert(locked == 1 && pg->flags == PG_FREE);
	LIST_REMOVE(pg, pageq.list);
	pg->flags = 0;
	nfree--;
	TAILQ_INSERT_TAIL(rlist, pg, pageq.queue);
}

static void
uvm_pagefree(struct vm_page *pg)
{

	assert(pg->flags == 0);
	pg->flags = PG_FREE;
	nfree++;
	LIST_INSERT_HEAD(&bucket.pgb_colors[0], pg, pageq.list);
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

/* NOWAIT requests do not reach the waiting search. */
static int
uvm_pglistalloc_contig_aggressive(int num, paddr_t low, paddr_t high,
    paddr_t alignment, paddr_t boundary, struct pglist *rlist,
    bool *waitedp)
{

	assert(!"aggressive search");
	return ENOMEM;
}

#include "pvr-bo-walk-functions.h"

void
walk_reset(unsigned long count, unsigned free_run, unsigned busy_run)
{
	unsigned long i;

	free(pages);
	pages = calloc(count, sizeof(*pages));
	assert(pages != NULL);
	npages = count;
	LIST_INIT(&bucket.pgb_colors[0]);
	hints[0] = 0;
	nfree = 0;
	uvmexp.npages = (int)count;
	for (i = 0; i < count; i++) {
		pages[i].pa = ptoa(i);
		if (i % (free_run + busy_run) < free_run)
			uvm_pagefree(&pages[i]);
	}
}

int
walk_free_pages(void)
{

	return nfree;
}

unsigned long
walk_looked(void)
{
	unsigned long n = looked;

	looked = 0;
	return n;
}

int
walk_alloc(size_t size, int max, struct walk_segment *segs, int *nsegs)
{
	struct pglist list;
	struct vm_page *pg;
	int error, n = 0;

	error = uvm_pglistalloc(size, 0, ptoa(npages), PAGE_SIZE, 0, &list,
	    max, 0);
	if (error != 0)
		return error;
	/* Join adjacent pages, as _bus_dmamem_alloc_range() does. */
	TAILQ_FOREACH(pg, &list, pageq.queue) {
		if (n != 0 && segs[n - 1].address + segs[n - 1].length == pg->pa)
			segs[n - 1].length += PAGE_SIZE;
		else {
			assert(n < max);
			segs[n].address = pg->pa;
			segs[n].length = PAGE_SIZE;
			n++;
		}
	}
	*nsegs = n;
	return 0;
}

void
walk_release(unsigned long address, size_t length)
{
	unsigned long page;

	for (page = atop(address); page < atop(address + length); page++)
		uvm_pagefree(&pages[page]);
}
