/*	$NetBSD: uvm_pglist.c,v 1.93 2026/08/23 22:08:41 riastradh Exp $	*/

/*-
 * Copyright (c) 1997, 2019 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Jason R. Thorpe of the Numerical Aerospace Simulation Facility,
 * NASA Ames Research Center, and by Andrew Doran.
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

/*
 * uvm_pglist.c: pglist functions
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: uvm_pglist.c,v 1.93 2026/08/23 22:08:41 riastradh Exp $");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/cpu.h>
#include <sys/atomic.h>
#include <sys/bitops.h>
#include <sys/condvar.h>
#include <sys/evcnt.h>
#include <sys/kauth.h>
#include <sys/kernel.h>
#include <sys/kmem.h>
#include <sys/kthread.h>
#include <sys/mutex.h>
#include <sys/resourcevar.h>
#include <sys/sched.h>
#include <sys/sdt.h>
#include <sys/sysctl.h>
#include <sys/time.h>

#include <uvm/uvm.h>
#include <uvm/uvm_pdpolicy.h>
#include <uvm/uvm_pgflcache.h>

#ifdef VM_PAGE_ALLOC_MEMORY_STATS
#define	STAT_INCR(v)	(v)++
#define	STAT_DECR(v)	do { \
		if ((v) == 0) \
			printf("%s:%d -- Already 0!\n", __FILE__, __LINE__); \
		else \
			(v)--; \
	} while (/*CONSTCOND*/ 0)
u_long	uvm_pglistalloc_npages;
#else
#define	STAT_INCR(v)
#define	STAT_DECR(v)
#endif

kmutex_t uvm_pglistalloc_contig_lock;

/*
 * Origin: EmberBSD (AI-assisted).
 *
 * A request that may wait keeps the pages that it has while it sleeps.  It
 * takes them only above a floor of free memory, so that other users still
 * get pages.  A larger request gives up after a limit: with fragmented or
 * too small memory it would otherwise wait for ever.  A small contiguous
 * request releases its pages and the search lock after the limit and starts
 * again, so that the requests behind it get their turn.
 */
#define	PGLIST_SMALL_PAGES	8	/* such a request does not give up */
#define	PGLIST_SEARCH_SECONDS	60	/* one contiguous search */
#define	PGLIST_STALL_SECONDS	10	/* a list without progress */
#define	PGLIST_PAUSE_MS		50
#define	PGLIST_SCAN_MS		50	/* least time between two searches */

/* Free pages that a waiting request leaves to others. */
static int
uvm_pglist_floor(void)
{

	return MAX(uvmexp.freemin,
	    uvmexp.reserve_pagedaemon + uvmexp.reserve_kernel);
}

static bool
uvm_pglist_overdue(int since, int seconds)
{

	return (unsigned)getticks() - (unsigned)since >=
	    (unsigned)(seconds * hz);
}

/*
 * Wait for the pagedaemon.  It wakes us at once while there is free memory,
 * so also pause when the earlier wait did not give a page.
 */
static void
uvm_pglist_wait(const char *wmesg, uint64_t ticket, int idle)
{

	uvm_wait(wmesg, ticket);
	if (idle > 1)
		(void)kpause(wmesg, false, MAX(1, mstohz(PGLIST_PAUSE_MS)),
		    NULL);
}

/*
 * Contiguous allocation statistics (vmstat -e, group "uvm contig"):
 * how each request was satisfied, the pages the aggressive loop
 * allocated while searching (a measure of the pressure it caused),
 * and how long requests took, failed ones included, from draining the
 * per-CPU free page caches to the answer, sleeps for memory included.
 * Aggregates only, readable by anyone.
 */
#define	CONTIG_EVCNT_DEFINE(name, desc)					\
static struct evcnt uvm_contig_ev_##name =				\
    EVCNT_INITIALIZER(EVCNT_TYPE_MISC, NULL, "uvm contig", desc);	\
EVCNT_ATTACH_STATIC(uvm_contig_ev_##name)

CONTIG_EVCNT_DEFINE(requests, "requests");
CONTIG_EVCNT_DEFINE(freerun, "free run found");
CONTIG_EVCNT_DEFINE(aggrruns, "aggressive loop runs");
CONTIG_EVCNT_DEFINE(aggressive, "aggressive loop succeeded");
CONTIG_EVCNT_DEFINE(aggrpages, "aggressive loop pages taken");
CONTIG_EVCNT_DEFINE(failed, "failed");
CONTIG_EVCNT_DEFINE(lat1ms, "latency under 1 ms");
CONTIG_EVCNT_DEFINE(lat10ms, "latency under 10 ms");
CONTIG_EVCNT_DEFINE(lat100ms, "latency under 100 ms");
CONTIG_EVCNT_DEFINE(lat1s, "latency under 1 s");
CONTIG_EVCNT_DEFINE(latlong, "latency 1 s or more");

/* Serialises the counters above but aggrruns and aggrpages (contig lock). */
static kmutex_t uvm_contig_stat_lock;
static kmutex_t uvm_frag_lock;		/* vm.fragmentation, below */
static kcondvar_t uvm_frag_cv;		/* its work and results */
static void uvm_contig_account(int, int, int, uint64_t, int, bool);

/* vm.contig.stats; protected by uvm_contig_stat_lock. */
static struct uvm_contigstat uvm_contig_stats[UVM_CONTIG_ORDERS];

#define	CONTIG_FREERUN		1
#define	CONTIG_AGGRESSIVE	2

/* Arguments are a word wide: pages and microseconds fit everywhere. */
SDT_PROBE_DEFINE4(sdt, uvm, contig, request,
    "int"/*npages*/, "u_long"/*alignment in pages*/,
    "u_long"/*boundary in pages*/, "int"/*waitok*/);
SDT_PROBE_DEFINE3(sdt, uvm, contig, done,
    "int"/*error*/, "int"/*path*/, "u_long"/*microseconds*/);

/*
 * uvm_pglistalloc: allocate a list of pages
 *
 * => allocated pages are placed onto an rlist.  rlist is
 *    initialized by uvm_pglistalloc.
 * => returns 0 on success or errno on failure
 * => implementation allocates a single segment if any constraints are
 *	imposed by call arguments.
 * => doesn't take into account clean non-busy pages on inactive list
 *	that could be used(?)
 * => params:
 *	size		the size of the allocation, rounded to page size.
 *	low		the low address of the allowed allocation range.
 *	high		the high address of the allowed allocation range.
 *	alignment	memory must be aligned to this power-of-two boundary.
 *	boundary	no segment in the allocation may cross this
 *			power-of-two boundary (relative to zero).
 */

static void
uvm_pglist_add(struct vm_page *pg, struct pglist *rlist)
{
	struct pgfreelist *pgfl;
	struct pgflbucket *pgb;

	pgfl = &uvm.page_free[uvm_page_get_freelist(pg)];
	pgb = pgfl->pgfl_buckets[uvm_page_get_bucket(pg)];

#ifdef UVMDEBUG
	struct vm_page *tp;
	LIST_FOREACH(tp, &pgb->pgb_colors[VM_PGCOLOR(pg)], pageq.list) {
		if (tp == pg)
			break;
	}
	if (tp == NULL)
		panic("uvm_pglistalloc: page not on freelist");
#endif
	LIST_REMOVE(pg, pageq.list);
	pgb->pgb_nfree--;
    	CPU_COUNT(CPU_COUNT_FREEPAGES, -1);
	pg->flags = PG_CLEAN;
	pg->uobject = NULL;
	pg->uanon = NULL;
	TAILQ_INSERT_TAIL(rlist, pg, pageq.queue);
	STAT_INCR(uvm_pglistalloc_npages);
}

static bool
uvm_pglist_usable(const struct vm_page *pg, const struct pglist *held)
{

	return VM_PAGE_IS_FREE(pg) ||
	    (held != NULL && (pg->flags & PG_PGLCA) != 0);
}

/*
 * Find one run of num pages in a segment and put it on rlist.  A page of the
 * run is free, or is on the held list of the caller (held != NULL).
 */
static int
uvm_pglistalloc_c_ps(uvm_physseg_t psi, int num, paddr_t low, paddr_t high,
    paddr_t alignment, paddr_t boundary, struct pglist *rlist,
    struct pglist *held)
{
	long candidate, limit, first, candidateidx, end, idx;
	int skip;
	long pagemask;
	bool second_pass;
#ifdef DEBUG
	paddr_t idxpa, lastidxpa;
	paddr_t cidx = 0;	/* XXX: GCC */
#endif
#ifdef PGALLOC_VERBOSE
	printf("pgalloc: contig %d pgs from psi %d\n", num, psi);
#endif

	low = atop(low);
	high = atop(high);

	/*
	 * Make sure that physseg falls within with range to be allocated from.
	 */
	if (high <= uvm_physseg_get_avail_start(psi) ||
	    low >= uvm_physseg_get_avail_end(psi))
		return -1;

	/*
	 * We start our search at the just after where the last allocation
	 * succeeded.
	 */
	alignment = atop(alignment);
	first = roundup2(ulmax(low, uvm_physseg_get_avail_start(psi) +
		uvm_physseg_get_start_hint(psi)), alignment);
	candidate = first;
	limit = ulmin(high, uvm_physseg_get_avail_end(psi));
	pagemask = ~((boundary >> PAGE_SHIFT) - 1);
	skip = 0;
	second_pass = false;

	for (;;) {
		bool ok = true;
		signed int cnt;

		if (candidate > limit - num ||
		    (second_pass && candidate >= first)) {
			if (uvm_physseg_get_start_hint(psi) == 0 || second_pass) {
				/*
				 * We've run past the allowable range.
				 */
				return 0; /* FAIL = 0 pages*/
			}
			/*
			 * A run can straddle the hint. Limit only its
			 * starting page on the second pass.
			 */
			second_pass = true;
			candidate = roundup2(ulmax(low, uvm_physseg_get_avail_start(psi)), alignment);
			skip = 0;
			continue;
		}
		if (boundary != 0 &&
		    ((candidate ^ (candidate + num - 1)) & pagemask) != 0) {
			/*
			 * Region crosses boundary. Jump to the boundary
			 * just crossed and ensure alignment.
			 */
			candidate = (candidate + num - 1) & pagemask;
			candidate = roundup2(candidate, alignment);
			skip = 0;
			continue;
		}
#ifdef DEBUG
		/*
		 * Make sure this is a managed physical page.
		 */

		if (uvm_physseg_find(candidate, &cidx) != psi)
			panic("pgalloc contig: botch1");
		if (cidx != candidate - uvm_physseg_get_start(psi))
			panic("pgalloc contig: botch2");
		if (uvm_physseg_find(candidate + num - 1, &cidx) != psi)
			panic("pgalloc contig: botch3");
		if (cidx != candidate - uvm_physseg_get_start(psi) + num - 1)
			panic("pgalloc contig: botch4");
#endif
		candidateidx = candidate - uvm_physseg_get_start(psi);
		end = candidateidx + num;

		/*
		 * Found a suitable starting page.  See if the range is free.
		 */
#ifdef PGALLOC_VERBOSE
		printf("%s: psi=%d candidate=%#lx end=%#lx skip=%#x, align=%#"PRIxPADDR,
		    __func__, psi, candidateidx, end, skip, alignment);
#endif
		/*
		 * We start at the end and work backwards since if we find a
		 * non-free page, it makes no sense to continue.
		 *
		 * But on the plus size we have "vetted" some number of free
		 * pages.  If this iteration fails, we may be able to skip
		 * testing most of those pages again in the next pass.
		 */
		for (idx = end - 1; idx >= candidateidx + skip; idx--) {
			if (!uvm_pglist_usable(uvm_physseg_get_pg(psi, idx),
			    held)) {
				ok = false;
				break;
			}

#ifdef DEBUG
			if (idx > candidateidx) {
				idxpa = VM_PAGE_TO_PHYS(uvm_physseg_get_pg(psi, idx));
				lastidxpa = VM_PAGE_TO_PHYS(uvm_physseg_get_pg(psi, idx - 1));
				if ((lastidxpa + PAGE_SIZE) != idxpa) {
					/*
					 * Region not contiguous.
					 */
					panic("pgalloc contig: botch5");
				}
				if (boundary != 0 &&
				    ((lastidxpa ^ idxpa) & ~(boundary - 1))
				    != 0) {
					/*
					 * Region crosses boundary.
					 */
					panic("pgalloc contig: botch6");
				}
			}
#endif
		}

		if (ok) {
			while (skip-- > 0) {
				KDASSERT(uvm_pglist_usable(uvm_physseg_get_pg(psi,
				    candidateidx + skip), held));
			}
#ifdef PGALLOC_VERBOSE
			printf(": ok\n");
#endif
			break;
		}

#ifdef PGALLOC_VERBOSE
		printf(": non-free at %#lx\n", (unsigned long)(idx - candidateidx));
#endif
		/*
		 * count the number of pages we can advance
		 * since we know they aren't all free.
		 */
		cnt = idx + 1 - candidateidx;
		/*
		 * now round up that to the needed alignment.
		 */
		cnt = roundup2(cnt, alignment);
		/*
		 * The number of pages we can skip checking
		 * (might be 0 if cnt > num).
		 */
		skip = MAX(num - cnt, 0);
		candidate += cnt;
	}

	/*
	 * we have a chunk of memory that conforms to the requested constraints.
	 */
	for (idx = candidateidx; idx < end; idx++) {
		struct vm_page *pg = uvm_physseg_get_pg(psi, idx);

		if (VM_PAGE_IS_FREE(pg)) {
			uvm_pglist_add(pg, rlist);
		} else {
			TAILQ_REMOVE(held, pg, pageq.queue);
			pg->flags &= ~PG_PGLCA;
			TAILQ_INSERT_TAIL(rlist, pg, pageq.queue);
			STAT_INCR(uvm_pglistalloc_npages);
		}
	}

	/*
	 * the next time we need to search this segment, start after this
	 * chunk of pages we just allocated.
	 */
	uvm_physseg_set_start_hint(psi, candidate + num -
	    uvm_physseg_get_avail_start(psi));
	KASSERTMSG(uvm_physseg_get_start_hint(psi) <=
	    uvm_physseg_get_avail_end(psi) - uvm_physseg_get_avail_start(psi),
	    "%lx %lu (%#lx) <= %#"PRIxPADDR" - %#"PRIxPADDR" (%#"PRIxPADDR")",
	    candidate + num,
	    uvm_physseg_get_start_hint(psi), uvm_physseg_get_start_hint(psi),
	    uvm_physseg_get_avail_end(psi), uvm_physseg_get_avail_start(psi),
	    uvm_physseg_get_avail_end(psi) - uvm_physseg_get_avail_start(psi));

#ifdef PGALLOC_VERBOSE
	printf("got %d pgs\n", num);
#endif
	return num; /* number of pages allocated */
}

/*
 * Look for a run in all segments.
 *
 * => free lists locked
 */
static bool
uvm_pglistalloc_scan(int num, paddr_t low, paddr_t high, paddr_t alignment,
    paddr_t boundary, struct pglist *rlist, struct pglist *held)
{
	uvm_physseg_t psi;
	int fl;

	for (fl = 0; fl < VM_NFREELIST; fl++) {
#if (VM_PHYSSEG_STRAT == VM_PSTRAT_BIGFIRST)
		for (psi = uvm_physseg_get_last(); uvm_physseg_valid_p(psi); psi = uvm_physseg_get_prev(psi))
#else
		for (psi = uvm_physseg_get_first(); uvm_physseg_valid_p(psi); psi = uvm_physseg_get_next(psi))
#endif
		{
			if (uvm_physseg_get_free_list(psi) != fl)
				continue;

			if (uvm_pglistalloc_c_ps(psi, num, low, high,
			    alignment, boundary, rlist, held) == num)
				return true;
		}
	}
	return false;
}

static int
uvm_pglistalloc_contig_aggressive(int num, paddr_t low, paddr_t high,
    paddr_t alignment, paddr_t boundary, struct pglist *rlist,
    bool *waitedp)
{
	uint64_t ticket;
	struct vm_page *pg;
	struct pglist held;
	int batch, error, idle, next, since, start;
	bool found, last, took;

	/*
	 * Allocate pages the normal way and hold them.  The pagedaemon
	 * will evict pages as we go and we are very likely to get a run of
	 * free and held pages eventually.  Take only what is above the
	 * floor: the rest of the system must go on while we wait.
	 *
	 * A search of all pages takes the free list locks: bound the share
	 * of time that it uses.
	 */

	TAILQ_INIT(&held);
again:
	error = ENOMEM;
	idle = 0;
	mutex_enter(&uvm_pglistalloc_contig_lock);
	uvm_contig_ev_aggrruns.ev_count++;
	since = next = getticks();
	for (;;) {
		ticket = uvm_wait_prepare();
		took = false;
		for (batch = uvm_availmem(false) - uvm_pglist_floor();
		     batch > 0; batch--) {
			pg = uvm_pagealloc(NULL, 0, NULL, 0);
			if (pg == NULL)
				break;
			uvm_contig_ev_aggrpages.ev_count++; /* contig lock held */
			pg->flags |= PG_PGLCA;
			TAILQ_INSERT_HEAD(&held, pg, pageq.queue);
			took = true;
		}

		last = uvm_pglist_overdue(since, PGLIST_SEARCH_SECONDS) ||
		    !uvm_reclaimable();
		start = getticks();
		if (last || (int)((unsigned)start - (unsigned)next) >= 0) {
			uvm_pgfl_lock();
			found = uvm_pglistalloc_scan(num, low, high, alignment,
			    boundary, rlist, &held);
			uvm_pgfl_unlock();
			if (found) {
				error = 0;
				break;
			}
			next = (int)((unsigned)getticks() +
			    (unsigned)MAX(MAX(1, mstohz(PGLIST_SCAN_MS)),
			    10 * (getticks() - start)));
		}
		if (last)
			break;
		idle = took ? 0 : idle + 1;
		*waitedp = true;
		uvm_pglist_wait("pglac2", ticket, idle);
	}

	/*
	 * Free all the pages that we didn't need.
	 */

	while (!TAILQ_EMPTY(&held)) {
		pg = TAILQ_FIRST(&held);
		TAILQ_REMOVE(&held, pg, pageq.queue);
		pg->flags &= ~PG_PGLCA;
		uvm_pagefree(pg);
	}
	mutex_exit(&uvm_pglistalloc_contig_lock);

	/* A small request waits for as long as memory can be reclaimed. */
	if (error != 0 && num <= PGLIST_SMALL_PAGES && uvm_reclaimable()) {
		(void)kpause("pglac3", false,
		    MAX(1, mstohz(PGLIST_PAUSE_MS)), NULL);
		*waitedp = true;
		goto again;
	}
	return error;
}

static int
uvm_pglistalloc_contig(int num, paddr_t low, paddr_t high, paddr_t alignment,
    paddr_t boundary, struct pglist *rlist, int waitok, int *pathp,
    bool *waitedp)
{
	int error;

	/* Default to "lose". */
	error = ENOMEM;

	/*
	 * Block all memory allocation and lock the free list.
	 */
	uvm_pgfl_lock();

	/* Are there even any free pages? */
	if (uvm_availmem(false) <=
	    (uvmexp.reserve_pagedaemon + uvmexp.reserve_kernel))
		goto out;

	if (uvm_pglistalloc_scan(num, low, high, alignment, boundary, rlist,
	    NULL)) {
#ifdef PGALLOC_VERBOSE
		printf("pgalloc: %"PRIxMAX"-%"PRIxMAX"\n",
		       (uintmax_t) VM_PAGE_TO_PHYS(TAILQ_FIRST(rlist)),
		       (uintmax_t) VM_PAGE_TO_PHYS(TAILQ_LAST(rlist, pglist)));
#endif
		error = 0;
		*pathp = CONTIG_FREERUN;
	}
out:
	uvm_pgfl_unlock();

	/*
	 * If that didn't work, try the more aggressive approach.
	 */

	if (error) {
		if (waitok) {
			error = uvm_pglistalloc_contig_aggressive(num, low, high,
			    alignment, boundary, rlist, waitedp);
			if (error == 0)
				*pathp = CONTIG_AGGRESSIVE;
		} else {
			uvm_pglistfree(rlist);
			uvm_kick_pdaemon();
		}
	}
	return error;
}

static int
uvm_pglistalloc_s_ps(uvm_physseg_t psi, int num, paddr_t low, paddr_t high,
    struct pglist *rlist)
{
	int todo;
	long limit, candidate;
	struct vm_page *pg;
	bool second_pass;
#ifdef PGALLOC_VERBOSE
	printf("pgalloc: simple %d pgs from psi %d\n", num, psi);
#endif

	KASSERT(uvm_physseg_get_start(psi) <= uvm_physseg_get_avail_start(psi));
	KASSERT(uvm_physseg_get_start(psi) <= uvm_physseg_get_avail_end(psi));
	KASSERT(uvm_physseg_get_avail_start(psi) <= uvm_physseg_get_end(psi));
	KASSERT(uvm_physseg_get_avail_end(psi) <= uvm_physseg_get_end(psi));

	low = atop(low);
	high = atop(high);

	/*
	 * Make sure that physseg falls within with range to be allocated from.
	 */
	if (high <= uvm_physseg_get_avail_start(psi) ||
	    low >= uvm_physseg_get_avail_end(psi))
		return -1;

	todo = num;
	candidate = ulmax(low, uvm_physseg_get_avail_start(psi) +
	    uvm_physseg_get_start_hint(psi));
	limit = ulmin(high, uvm_physseg_get_avail_end(psi));
	pg = uvm_physseg_get_pg(psi, candidate - uvm_physseg_get_start(psi));
	second_pass = false;

again:
	for (;; candidate++, pg++) {
		if (candidate >= limit) {
			if (uvm_physseg_get_start_hint(psi) == 0 || second_pass) {
				candidate = limit - 1;
				break;
			}
			second_pass = true;
			candidate = ulmax(low, uvm_physseg_get_avail_start(psi));
			limit = ulmin(limit, uvm_physseg_get_avail_start(psi) +
			    uvm_physseg_get_start_hint(psi));
			pg = uvm_physseg_get_pg(psi, candidate - uvm_physseg_get_start(psi));
			goto again;
		}
#if defined(DEBUG)
		{
			paddr_t cidx = 0;
			const uvm_physseg_t bank = uvm_physseg_find(candidate, &cidx);
			KDASSERTMSG(bank == psi,
			    "uvm_physseg_find(%#lx) (%"PRIxPHYSSEG ") != psi %"PRIxPHYSSEG,
			     candidate, bank, psi);
			KDASSERTMSG(cidx == candidate - uvm_physseg_get_start(psi),
			    "uvm_physseg_find(%#lx): %#"PRIxPADDR" != off %"PRIxPADDR,
			     candidate, cidx, (paddr_t)candidate - uvm_physseg_get_start(psi));
		}
#endif
		if (VM_PAGE_IS_FREE(pg) == 0)
			continue;

		uvm_pglist_add(pg, rlist);
		if (--todo == 0) {
			break;
		}
	}

	/*
	 * The next time we need to search this segment,
	 * start just after the pages we just allocated.
	 */
	uvm_physseg_set_start_hint(psi, candidate + 1 - uvm_physseg_get_avail_start(psi));
	KASSERTMSG(uvm_physseg_get_start_hint(psi) <= uvm_physseg_get_avail_end(psi) -
	    uvm_physseg_get_avail_start(psi),
	    "%#lx %lu (%#lx) <= %#"PRIxPADDR" - %#"PRIxPADDR" (%#"PRIxPADDR")",
	    candidate + 1,
	    uvm_physseg_get_start_hint(psi),
	    uvm_physseg_get_start_hint(psi),
	    uvm_physseg_get_avail_end(psi),
	    uvm_physseg_get_avail_start(psi),
	    uvm_physseg_get_avail_end(psi) - uvm_physseg_get_avail_start(psi));

#ifdef PGALLOC_VERBOSE
	printf("got %d pgs\n", num - todo);
#endif
	return (num - todo); /* number of pages allocated */
}

/*
 * Origin: EmberBSD (AI-assisted).
 *
 * Take one page from the free lists.  The walk of the page array below can
 * visit every page of a segment to find one free page; on a board with a
 * full segment one page then costs milliseconds with all free lists locked.
 *
 * A narrow [low, high) window can put many free pages outside it.  Stop
 * after PGLIST_FREE_REJECTS of them and let the array walk do that case.
 *
 * => free lists locked, per-CPU caches empty
 */
#define	PGLIST_FREE_REJECTS	256

static bool
uvm_pglistalloc_s_free(paddr_t low, paddr_t high, struct pglist *rlist)
{
	struct pgflbucket *pgb;
	struct vm_page *pg;
	paddr_t pa;
	int fl, b, c, rejects;

	rejects = 0;
	for (fl = 0; fl < VM_NFREELIST; fl++) {
		for (b = 0; b < uvm.bucketcount; b++) {
			pgb = uvm.page_free[fl].pgfl_buckets[b];
			for (c = 0; c < uvmexp.ncolors; c++) {
				LIST_FOREACH(pg, &pgb->pgb_colors[c],
				    pageq.list) {
					pa = VM_PAGE_TO_PHYS(pg);
					if (pa >= low && pa < high) {
						uvm_pglist_add(pg, rlist);
						return true;
					}
					if (++rejects == PGLIST_FREE_REJECTS)
						return false;
				}
			}
		}
	}
	return false;
}

static int
uvm_pglistalloc_simple(int num, paddr_t low, paddr_t high,
    struct pglist *rlist, int waitok)
{
	int fl, error;
	int avail, excess, idle, left, since, total, want;
	struct vm_page *pg;
	uint64_t ticket;
	uvm_physseg_t psi;
	/* Origin: EmberBSD (AI-assisted), remove the unused allocation retry count. */

	/* Default to "lose". */
	error = ENOMEM;
	total = left = num;
	idle = 0;
	since = getticks();

again:
	ticket = uvm_wait_prepare();

	/*
	 * Block all memory allocation and lock the free list.
	 */
	uvm_pgfl_lock();

	/* Are there even any free pages? */
	avail = uvm_availmem(false);
	if (avail <= (uvmexp.reserve_pagedaemon + uvmexp.reserve_kernel))
		goto out;

	/*
	 * A request that does not fit now keeps what it gets while it waits.
	 * It takes only what is above the floor.
	 */
	want = num;
	if (waitok &&
	    num > avail - (uvmexp.reserve_pagedaemon + uvmexp.reserve_kernel))
		want = MIN(num, avail - uvm_pglist_floor());
	if (want <= 0)
		goto out;

	/*
	 * Only for one page: a larger request keeps the address order of the
	 * walk, and with it the segments that the walk can merge.
	 */
	if (num == 1 && uvm_pglistalloc_s_free(low, high, rlist)) {
		num = 0;
		error = 0;
		goto out;
	}

	for (fl = 0; fl < VM_NFREELIST; fl++) {
#if (VM_PHYSSEG_STRAT == VM_PSTRAT_BIGFIRST)
		for (psi = uvm_physseg_get_last(); uvm_physseg_valid_p(psi); psi = uvm_physseg_get_prev(psi))
#else
		for (psi = uvm_physseg_get_first(); uvm_physseg_valid_p(psi); psi = uvm_physseg_get_next(psi))
#endif
		{
			if (uvm_physseg_get_free_list(psi) != fl)
				continue;

			int done = uvm_pglistalloc_s_ps(psi, want, low, high,
			    rlist);
			if (done >= 0) {
				num -= done;
				want -= done;
			}
			if (num == 0)
				error = 0;
			if (want == 0)
				goto out;
		}

	}
out:
	/*
	 * check to see if we need to generate some free pages waking
	 * the pagedaemon.
	 */

	uvm_pgfl_unlock();
	uvm_kick_pdaemon();

	if (error) {
		if (waitok) {
			/*
			 * The address window can hold less than the request
			 * expected: do not sleep with memory below the floor.
			 */
			for (excess = uvm_pglist_floor() - uvm_availmem(false);
			    excess > 0 &&
			    (pg = TAILQ_LAST(rlist, pglist)) != NULL;
			    excess--) {
				TAILQ_REMOVE(rlist, pg, pageq.queue);
				uvm_pagefree(pg);
				STAT_DECR(uvm_pglistalloc_npages);
				num++;
			}
			if (num < left) {
				/* Progress: the limit starts again. */
				left = num;
				idle = 0;
				since = getticks();
			} else {
				idle++;
			}
			if (total <= PGLIST_SMALL_PAGES ||
			    !uvm_pglist_overdue(since,
			    PGLIST_STALL_SECONDS)) {
				uvm_pglist_wait("pglalloc", ticket, idle);
				goto again;
			}
			uvm_pglistfree(rlist);
		} else
			uvm_pglistfree(rlist);
	}
#ifdef PGALLOC_VERBOSE
	if (!error)
		printf("pgalloc: %"PRIxMAX"..%"PRIxMAX"\n",
		       (uintmax_t) VM_PAGE_TO_PHYS(TAILQ_FIRST(rlist)),
		       (uintmax_t) VM_PAGE_TO_PHYS(TAILQ_LAST(rlist, pglist)));
#endif
	return (error);
}

int
uvm_pglistalloc(psize_t size, paddr_t low, paddr_t high, paddr_t alignment,
    paddr_t boundary, struct pglist *rlist, int nsegs, int waitok)
{
	uvm_physseg_t psi;
	int num, res;

	KASSERT(!cpu_intr_p());
	KASSERT(!cpu_softintr_p());
	KASSERT((alignment & (alignment - 1)) == 0);
	KASSERT((boundary & (boundary - 1)) == 0);

	TAILQ_INIT(rlist);

	/*
	 * Our allocations are always page granularity, so our alignment
	 * must be, too.
	 */
	if (alignment < PAGE_SIZE)
		alignment = PAGE_SIZE;
	if (boundary != 0 && boundary < size)
		return (EINVAL);
	num = atop(round_page(size));
	/* No wait can satisfy a request for more than this. */
	if (num > uvmexp.npages - uvmexp.wired)
		return ENOMEM;
	if (low > (paddr_t)-1 - (alignment - 1))
		return EINVAL;
	low = roundup2(low, alignment);

	/* Reject an empty address window even when free pages are reserved. */
	if (atop(low) >= atop(high))
		return EINVAL;
	for (psi = uvm_physseg_get_first(); uvm_physseg_valid_p(psi);
	     psi = uvm_physseg_get_next(psi)) {
		if (atop(high) > uvm_physseg_get_avail_start(psi) &&
		    atop(low) < uvm_physseg_get_avail_end(psi))
			break;
	}
	if (!uvm_physseg_valid_p(psi))
		return EINVAL;

	if (nsegs < num || alignment != PAGE_SIZE || boundary != 0) {
		struct timespec t0, t1;
		uint64_t ns;
		int path = 0;
		bool waited = false;

		/* Timed from the drain of the per-CPU free page caches. */
		SDT_PROBE4(sdt, uvm, contig, request, num, atop(alignment),
		    atop(boundary), waitok);
		nanouptime(&t0);
		uvm_pgflcache_pause();
		res = uvm_pglistalloc_contig(num, low, high, alignment,
					     boundary, rlist, waitok, &path,
					     &waited);
		uvm_pgflcache_resume();
		nanouptime(&t1);
		timespecsub(&t1, &t0, &t1);
		ns = (uint64_t)t1.tv_sec * 1000000000 + t1.tv_nsec;
		SDT_PROBE3(sdt, uvm, contig, done, res, path, ns / 1000);
		uvm_contig_account(num, res, path, ns, waitok, waited);
	} else {
		/*
		 * Turn off the caching of free pages - we need everything
		 * to be on the global freelists.
		 */
		uvm_pgflcache_pause();
		res = uvm_pglistalloc_simple(num, low, high, rlist, waitok);
		uvm_pgflcache_resume();
	}

	return (res);
}

/*
 * Allocate a multi-page run for a caller that can take sleep locks.
 * Do not wait for memory. Transfer the pages to the kmem mapping so
 * uvm_km_kmem_free can release them even in interrupt context.
 */
int
uvm_km_kmem_alloc_contig(vmem_t *vm, vmem_size_t size, vmem_addr_t *addr)
{
	struct pglist pages;
	struct vm_page *pg;
	vmem_addr_t va;
	int error;

	if (size <= PAGE_SIZE || (size & PAGE_MASK) || atop(size) > INT_MAX)
		return EINVAL;
	error = vmem_alloc(vm, size, VM_NOSLEEP | VM_INSTANTFIT, &va);
	if (error)
		return error;
	error = uvm_pglistalloc(size, 0, (paddr_t)-1, PAGE_SIZE, 0,
	    &pages, 1, 0);
	if (error) {
		vmem_free(vm, va, size);
		return error;
	}

	*addr = va;
	while ((pg = TAILQ_FIRST(&pages)) != NULL) {
		TAILQ_REMOVE(&pages, pg, pageq.queue);
		STAT_DECR(uvm_pglistalloc_npages);
		pmap_kenter_pa(va, VM_PAGE_TO_PHYS(pg),
		    VM_PROT_READ | VM_PROT_WRITE, PMAP_KMPAGE);
		va += PAGE_SIZE;
	}
	KASSERT(va == *addr + size);
	pmap_update(pmap_kernel());
	return 0;
}

/*
 * uvm_pglistfree: free a list of pages
 *
 * => pages should already be unmapped
 */

void
uvm_pglistfree(struct pglist *list)
{
	struct vm_page *pg;

	KASSERT(!cpu_intr_p());
	KASSERT(!cpu_softintr_p());

	while ((pg = TAILQ_FIRST(list)) != NULL) {
		TAILQ_REMOVE(list, pg, pageq.queue);
		uvm_pagefree(pg);
		STAT_DECR(uvm_pglistalloc_npages);
	}
}

void
uvm_pglistalloc_init(void)
{

	mutex_init(&uvm_pglistalloc_contig_lock, MUTEX_DEFAULT, IPL_NONE);
	mutex_init(&uvm_contig_stat_lock, MUTEX_DEFAULT, IPL_NONE);
	mutex_init(&uvm_frag_lock, MUTEX_DEFAULT, IPL_NONE);
	cv_init(&uvm_frag_cv, "fragwalk");
}

static void
uvm_contig_account(int num, int error, int path, uint64_t ns, int waitok,
    bool waited)
{
	struct uvm_contigstat *uc;
	int order;

	order = num < 2 ? 0 : MIN(ilog2((u_int)num), UVM_CONTIG_ORDERS - 1);
	uc = &uvm_contig_stats[order];
	mutex_enter(&uvm_contig_stat_lock);
	uvm_contig_ev_requests.ev_count++;
	uc->uc_requests++;
	if (error != 0) {
		uvm_contig_ev_failed.ev_count++;
		uc->uc_failed++;
		if (!waitok && error == ENOMEM)
			uc->uc_nowait++;
	} else if (path == CONTIG_FREERUN) {
		uvm_contig_ev_freerun.ev_count++;
		uc->uc_freerun++;
	} else if (path == CONTIG_AGGRESSIVE) {
		uvm_contig_ev_aggressive.ev_count++;
		uc->uc_aggressive++;
	}
	if (waited)
		uc->uc_waited++;
	uc->uc_ns += ns;
	if (ns > uc->uc_ns_max)
		uc->uc_ns_max = ns;
	if (ns < 1000000)
		uvm_contig_ev_lat1ms.ev_count++;
	else if (ns < 10000000)
		uvm_contig_ev_lat10ms.ev_count++;
	else if (ns < 100000000)
		uvm_contig_ev_lat100ms.ev_count++;
	else if (ns < 1000000000)
		uvm_contig_ev_lat1s.ev_count++;
	else
		uvm_contig_ev_latlong.ev_count++;
	mutex_exit(&uvm_contig_stat_lock);
}

static int
sysctl_vm_contig_stats(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct uvm_contigstat *stats;
	int error;

	stats = kmem_alloc(sizeof(uvm_contig_stats), KM_SLEEP);
	mutex_enter(&uvm_contig_stat_lock);
	memcpy(stats, uvm_contig_stats, sizeof(uvm_contig_stats));
	mutex_exit(&uvm_contig_stat_lock);
	node.sysctl_data = stats;
	node.sysctl_size = sizeof(uvm_contig_stats);
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	kmem_free(stats, sizeof(uvm_contig_stats));
	return error;
}

/*
 * vm.fragmentation: for each physical segment, the free-run histogram
 * (struct uvm_fragstat).
 *
 * Walking every page costs time in proportion to memory, so reads never
 * walk: they copy the last snapshot.  A kernel thread makes snapshots
 * on demand -- when a read finds the last one older than
 * vm.fragmentation.interval -- and paces itself to
 * vm.fragmentation.budget percent of one CPU, sleeping after each chunk
 * of pages in proportion to the CPU time the chunk took.  However
 * often anyone reads, the walk costs at most that share; allocation and
 * free pay nothing.  A reader with privilege does not get figures older
 * than the interval: its read, like a write to
 * vm.fragmentation.refresh, asks for one unpaced walk and waits for it.
 * A walker asleep for its budget wakes for such a request.
 *
 * The pages' free flags are read without the free list lock: a
 * snapshot, approximate while memory is being allocated, but every
 * free page counted is in exactly one counted run.  The segments are
 * walked without a lock: nothing unplugs physical memory at run time
 * (UVM_HOTPLUG is enabled in no configuration).
 */
#define	UVM_FRAG_CHUNK	16384		/* pages between pacing points */

static struct lwp *uvm_frag_lwp;
static bool uvm_frag_starting;
static bool uvm_frag_busy;		/* a walk is running */
static u_int uvm_frag_urgent;		/* walk unpaced (atomic) */
static uint64_t uvm_frag_gen;		/* snapshots made */
static uint64_t uvm_frag_want;		/* snapshots asked for */
static struct uvm_fragstat *uvm_frag_snap;
static int uvm_frag_nsnap;		/* segments in the snapshot */
static int uvm_frag_asnap;		/* uvm_frag_snap allocated for */
static uint64_t uvm_frag_when;		/* uptime (ns) the walk ended */
static int uvm_frag_interval = 1000;	/* ms; tunable */
static int uvm_frag_budget = 1;		/* percent of a CPU; tunable */

struct uvm_frag_pace {
	u_int		budget;		/* percent; 100: unpaced */
	uint64_t	rt0;		/* run time at the chunk's start */
	uint64_t	debt;		/* ns still to sleep */
};

static uint64_t
uvm_frag_now(void)
{
	struct timespec ts;

	nanouptime(&ts);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* The walker's own run time: time it waited for a CPU does not count. */
static uint64_t
uvm_frag_rtime(void)
{
	struct bintime bt = { 0, 0 };
	struct timespec ts;

	addrulwp(curlwp, &bt);
	bintime2timespec(&bt, &ts);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/*
 * Sleep off the chunk just walked, beyond the budget.  The sleep ends
 * early, and the debt is dropped, when a walk is wanted at once.
 */
static void
uvm_frag_pace(struct uvm_frag_pace *p)
{
	const uint64_t tick_ns = 1000000000 / hz;
	const uint64_t rt = uvm_frag_rtime();
	uint64_t t0, now;

	if (atomic_load_relaxed(&uvm_frag_urgent))
		p->budget = 100;
	if (rt > p->rt0)
		p->debt += (rt - p->rt0) * (100 - p->budget) / p->budget;
	if (p->budget == 100)
		p->debt = 0;
	if (p->debt < tick_ns) {
		preempt_point();
		p->rt0 = uvm_frag_rtime();
		return;
	}

	mutex_enter(&uvm_frag_lock);
	t0 = uvm_frag_now();
	while (p->debt >= tick_ns && !atomic_load_relaxed(&uvm_frag_urgent)) {
		(void)cv_timedwait(&uvm_frag_cv, &uvm_frag_lock,
		    (int)MIN(p->debt / tick_ns, INT_MAX));
		now = uvm_frag_now();
		p->debt -= MIN(p->debt, now - t0);
		t0 = now;
	}
	mutex_exit(&uvm_frag_lock);
	p->rt0 = uvm_frag_rtime();
}

static void
uvm_fragstat_seg(uvm_physseg_t psi, struct uvm_fragstat *uf,
    struct uvm_frag_pace *pace)
{
	paddr_t i, n;
	uint64_t run;

	memset(uf, 0, sizeof(*uf));
	n = uvm_physseg_get_end(psi) - uvm_physseg_get_start(psi);
	uf->uf_npages = n;
	uf->uf_freelist = uvm_physseg_get_free_list(psi);
	run = 0;
	for (i = 0; i <= n; i++) {
		const bool isfree = i < n &&
		    (atomic_load_relaxed(&uvm_physseg_get_pg(psi, i)->flags) &
		    PG_FREE) != 0;

		if (isfree) {
			run++;
			uf->uf_nfree++;
		} else if (run != 0) {
			u_int k = MIN(ilog2(run), UVM_FRAG_ORDERS - 1);

			uf->uf_runs[k]++;
			uf->uf_maxrun = MAX(uf->uf_maxrun, run);
			run = 0;
		}
		if ((i % UVM_FRAG_CHUNK) == UVM_FRAG_CHUNK - 1)
			uvm_frag_pace(pace);
	}
}

static int
uvm_frag_nseg(void)
{
	uvm_physseg_t psi;
	int n = 0;

	for (psi = uvm_physseg_get_first(); uvm_physseg_valid_p(psi);
	     psi = uvm_physseg_get_next(psi))
		n++;
	return n;
}

static void
uvm_frag_thread(void *arg)
{
	struct uvm_fragstat *buf = NULL, *t;
	struct uvm_frag_pace pace;
	uvm_physseg_t psi;
	int abuf = 0, nseg, i;

	mutex_enter(&uvm_frag_lock);
	for (;;) {
		while (uvm_frag_want <= uvm_frag_gen)
			cv_wait(&uvm_frag_cv, &uvm_frag_lock);
		uvm_frag_busy = true;
		pace.budget = atomic_swap_uint(&uvm_frag_urgent, 0) ? 100 :
		    atomic_load_relaxed(&uvm_frag_budget);
		mutex_exit(&uvm_frag_lock);

		nseg = uvm_frag_nseg();
		if (nseg > abuf) {
			if (buf != NULL)
				kmem_free(buf, abuf * sizeof(*buf));
			buf = kmem_alloc(nseg * sizeof(*buf), KM_SLEEP);
			abuf = nseg;
		}
		pace.rt0 = uvm_frag_rtime();
		pace.debt = 0;
		i = 0;
		for (psi = uvm_physseg_get_first();
		     uvm_physseg_valid_p(psi) && i < nseg;
		     psi = uvm_physseg_get_next(psi))
			uvm_fragstat_seg(psi, &buf[i++], &pace);

		/* Publish: the walked buffer and the old one trade places. */
		mutex_enter(&uvm_frag_lock);
		t = uvm_frag_snap;
		uvm_frag_snap = buf;
		buf = t;
		nseg = uvm_frag_asnap;
		uvm_frag_asnap = abuf;
		abuf = nseg;
		uvm_frag_nsnap = i;
		uvm_frag_when = uvm_frag_now();
		uvm_frag_gen++;
		uvm_frag_busy = false;
		cv_broadcast(&uvm_frag_cv);
	}
}

/* Start the walker if it is not running.  Called with uvm_frag_lock. */
static int
uvm_frag_start(void)
{
	struct lwp *l;
	int error;

	while (uvm_frag_lwp == NULL) {
		if (uvm_frag_starting) {
			cv_wait(&uvm_frag_cv, &uvm_frag_lock);
			continue;
		}
		uvm_frag_starting = true;
		mutex_exit(&uvm_frag_lock);
		/* Time-sharing: even unpaced, user threads get the CPU. */
		error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_TS,
		    NULL, uvm_frag_thread, NULL, &l, "fragwalk");
		mutex_enter(&uvm_frag_lock);
		uvm_frag_starting = false;
		cv_broadcast(&uvm_frag_cv);
		if (error)
			return error;
		uvm_frag_lwp = l;
	}
	return 0;
}

/*
 * Ask for a snapshot that starts after this call and wait for it; a
 * running walk started before.  Called with uvm_frag_lock.
 */
static int
uvm_frag_fresh(void)
{
	const uint64_t target = uvm_frag_gen + (uvm_frag_busy ? 2 : 1);
	int error;

	if (uvm_frag_want < target)
		uvm_frag_want = target;
	atomic_store_relaxed(&uvm_frag_urgent, 1);
	cv_broadcast(&uvm_frag_cv);
	while (uvm_frag_gen < target) {
		error = cv_wait_sig(&uvm_frag_cv, &uvm_frag_lock);
		if (error)
			return error;
	}
	return 0;
}

static int
sysctl_vm_fragmentation(SYSCTLFN_ARGS)
{
	struct uvm_fragstat *buf;
	size_t need, have;
	bool stale, priv;
	int error;

	if (newp != NULL)
		return EPERM;
	have = uvm_frag_nseg() * sizeof(*buf);
	if (oldp == NULL) {
		*oldlenp = have;
		return 0;
	}
	priv = kauth_authorize_system(l->l_cred, KAUTH_SYSTEM_SYSCTL,
	    KAUTH_REQ_SYSTEM_SYSCTL_PRVT, NULL, NULL, NULL) == 0;

	/*
	 * We may wait for a walk: not with the sysctl tree locked.
	 * Allocate before taking our lock, so as not to hold up the
	 * walker.
	 */
	sysctl_unlock();
	buf = kmem_alloc(have, KM_SLEEP);
	mutex_enter(&uvm_frag_lock);
	error = uvm_frag_start();
	if (error == 0) {
		stale = uvm_frag_gen == 0 ||
		    uvm_frag_now() - uvm_frag_when >=
		    (uint64_t)atomic_load_relaxed(&uvm_frag_interval) *
		    1000000;
		if (uvm_frag_gen == 0 || (stale && priv)) {
			/* The first, or one who may have it now: wait. */
			error = uvm_frag_fresh();
		} else if (stale && uvm_frag_want <= uvm_frag_gen) {
			/* The others get the old one; a new one is coming. */
			uvm_frag_want = uvm_frag_gen + 1;
			cv_broadcast(&uvm_frag_cv);
		}
	}
	if (error == 0) {
		need = uvm_frag_nsnap * sizeof(*buf);
		if (*oldlenp < need || have < need) {
			/* Too small; or segments were added since we counted. */
			*oldlenp = need;
			error = ENOMEM;
		} else
			memcpy(buf, uvm_frag_snap, need);
	}
	mutex_exit(&uvm_frag_lock);

	if (error == 0) {
		error = sysctl_copyout(l, buf, oldp, need);
		if (error == 0)
			*oldlenp = need;
	}
	kmem_free(buf, have);
	sysctl_relock();
	return error;
}

static int
sysctl_vm_fragmentation_age(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int ms;

	mutex_enter(&uvm_frag_lock);
	ms = uvm_frag_gen == 0 ? -1 :
	    (int)MIN((uvm_frag_now() - uvm_frag_when) / 1000000, INT_MAX);
	mutex_exit(&uvm_frag_lock);
	node.sysctl_data = &ms;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static int
sysctl_vm_fragmentation_refresh(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int n = 0, error;

	node.sysctl_data = &n;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (n != 1)
		return EINVAL;
	sysctl_unlock();	/* not while we wait for the walk */
	mutex_enter(&uvm_frag_lock);
	error = uvm_frag_start();
	if (error == 0)
		error = uvm_frag_fresh();
	mutex_exit(&uvm_frag_lock);
	sysctl_relock();
	return error;
}

static int
sysctl_vm_fragmentation_tune(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int t, error;

	t = *(int *)rnode->sysctl_data;
	node.sysctl_data = &t;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (rnode->sysctl_data == &uvm_frag_budget ? t < 1 || t > 100 : t < 0)
		return EINVAL;
	atomic_store_relaxed((int *)rnode->sysctl_data, t);
	return 0;
}

SYSCTL_SETUP(sysctl_vm_fragmentation_setup, "vm.fragmentation")
{
	const struct sysctlnode *rnode;

	if (sysctl_createv(clog, 0, NULL, &rnode,
	    CTLFLAG_PERMANENT,
	    CTLTYPE_NODE, "fragmentation",
	    SYSCTL_DESCR("Free physical memory by run length"),
	    NULL, 0, NULL, 0,
	    CTL_VM, CTL_CREATE, CTL_EOL) != 0)
		return;
	sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT,
	    CTLTYPE_STRUCT, "stats",
	    SYSCTL_DESCR("Free-run histogram of each physical segment "
		"(struct uvm_fragstat), from the last walk"),
	    sysctl_vm_fragmentation, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT,
	    CTLTYPE_INT, "age",
	    SYSCTL_DESCR("Milliseconds since the last walk ended "
		"(-1: none yet)"),
	    sysctl_vm_fragmentation_age, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE,
	    CTLTYPE_INT, "interval",
	    SYSCTL_DESCR("Age in milliseconds at which a read starts "
		"a new walk"),
	    sysctl_vm_fragmentation_tune, 0, &uvm_frag_interval, 0,
	    CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE,
	    CTLTYPE_INT, "budget",
	    SYSCTL_DESCR("Percent of one CPU a walk may use (1-100)"),
	    sysctl_vm_fragmentation_tune, 0, &uvm_frag_budget, 0,
	    CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE,
	    CTLTYPE_INT, "refresh",
	    SYSCTL_DESCR("Write 1: walk now, unpaced, and wait for it"),
	    sysctl_vm_fragmentation_refresh, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);
}

SYSCTL_SETUP(sysctl_vm_contig_setup, "vm.contig")
{
	const struct sysctlnode *rnode;

	if (sysctl_createv(clog, 0, NULL, &rnode,
	    CTLFLAG_PERMANENT, CTLTYPE_NODE, "contig",
	    SYSCTL_DESCR("Contiguous allocation statistics"),
	    NULL, 0, NULL, 0, CTL_VM, CTL_CREATE, CTL_EOL) != 0)
		return;
	sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_STRUCT, "stats",
	    SYSCTL_DESCR("Contiguous requests by size (struct uvm_contigstat)"),
	    sysctl_vm_contig_stats, 0, NULL, sizeof(uvm_contig_stats),
	    CTL_CREATE, CTL_EOL);
}
