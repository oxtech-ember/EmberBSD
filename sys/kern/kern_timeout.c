/*	$NetBSD: kern_timeout.c,v 1.79 2023/10/08 13:23:05 ad Exp $	*/

/*-
 * Copyright (c) 2003, 2006, 2007, 2008, 2009, 2019, 2023
 *     The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Jason R. Thorpe, and by Andrew Doran.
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
 * Copyright (c) 2001 Thomas Nordin <nordin@openbsd.org>
 * Copyright (c) 2000-2001 Artur Grabowski <art@openbsd.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY
 * AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
 * THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL  DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 * OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
 * ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: kern_timeout.c,v 1.79 2023/10/08 13:23:05 ad Exp $");

/*
 * Timeouts are kept in a hierarchical timing wheel.  The c_time is the
 * value of c_cpu->cc_ticks when the timeout should be called.  There are
 * four levels with 256 buckets each. See 'Scheme 7' in "Hashed and
 * Hierarchical Timing Wheels: Efficient Data Structures for Implementing
 * a Timer Facility" by George Varghese and Tony Lauck.
 *
 * Some of the "math" in here is a bit tricky.  We have to beware of
 * wrapping ints.
 *
 * We use the fact that any element added to the queue must be added with
 * a positive time.  That means that any element `to' on the queue cannot
 * be scheduled to timeout further in time than INT_MAX, but c->c_time can
 * be positive or negative so comparing it with anything is dangerous.
 * The only way we can use the c->c_time value in any predictable way is
 * when we calculate how far in the future `to' will timeout - "c->c_time
 * - c->c_cpu->cc_ticks".  The result will always be positive for future
 * timeouts and 0 or negative for due timeouts.
 */

#define	_CALLOUT_PRIVATE

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/callout.h>
#include <sys/lwp.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/sleepq.h>
#include <sys/syncobj.h>
#include <sys/evcnt.h>
#include <sys/intr.h>
#include <sys/cpu.h>
#include <sys/kmem.h>
#include <sys/sdt.h>
#include <sys/bitops.h>
#include <sys/clockintr.h>
#include <sys/timetc.h>
#include <sys/time.h>
#ifdef CLOCKINTR
#include "opt_heartbeat.h"
#include <sys/heartbeat.h>
#endif

#ifdef DDB
#include <machine/db_machdep.h>
#include <ddb/db_interface.h>
#include <ddb/db_access.h>
#include <ddb/db_cpu.h>
#include <ddb/db_sym.h>
#include <ddb/db_output.h>
#endif

#define BUCKETS		1024
#define WHEELSIZE	256
#define WHEELMASK	255
#define WHEELBITS	8

#define MASKWHEEL(wheel, time) (((time) >> ((wheel)*WHEELBITS)) & WHEELMASK)

#define BUCKET(cc, rel, abs)						\
    (((rel) <= (1 << (2*WHEELBITS)))					\
    	? ((rel) <= (1 << WHEELBITS))					\
            ? &(cc)->cc_wheel[MASKWHEEL(0, (abs))]			\
            : &(cc)->cc_wheel[MASKWHEEL(1, (abs)) + WHEELSIZE]		\
        : ((rel) <= (1 << (3*WHEELBITS)))				\
            ? &(cc)->cc_wheel[MASKWHEEL(2, (abs)) + 2*WHEELSIZE]	\
            : &(cc)->cc_wheel[MASKWHEEL(3, (abs)) + 3*WHEELSIZE])

#ifdef CLOCKINTR
#define MOVEBUCKET(cc, wheel, time)	callout_bucket_move((cc), (wheel), (time))
#else
#define MOVEBUCKET(cc, wheel, time)					\
    CIRCQ_APPEND(&(cc)->cc_todo,					\
        &(cc)->cc_wheel[MASKWHEEL((wheel), (time)) + (wheel)*WHEELSIZE])
#endif

#ifdef CLOCKINTR
#define CALLOUT_CPU_CURRENT(cc)		callout_cpu_current(cc)
#define CALLOUT_TODO_WAKE(cc, t)	callout_todo_wake((cc), (t))
#else
#define CALLOUT_CPU_CURRENT(cc)		__nothing
#define CALLOUT_TODO_WAKE(cc, t)	__nothing
#endif

/*
 * Circular queue definitions.
 */

#define CIRCQ_INIT(list)						\
do {									\
        (list)->cq_next_l = (list);					\
        (list)->cq_prev_l = (list);					\
} while (/*CONSTCOND*/0)

#define CIRCQ_INSERT(elem, list)					\
do {									\
        (elem)->cq_prev_e = (list)->cq_prev_e;				\
        (elem)->cq_next_l = (list);					\
        (list)->cq_prev_l->cq_next_l = (elem);				\
        (list)->cq_prev_l = (elem);					\
} while (/*CONSTCOND*/0)

#define CIRCQ_APPEND(fst, snd)						\
do {									\
        if (!CIRCQ_EMPTY(snd)) {					\
                (fst)->cq_prev_l->cq_next_l = (snd)->cq_next_l;		\
                (snd)->cq_next_l->cq_prev_l = (fst)->cq_prev_l;		\
                (snd)->cq_prev_l->cq_next_l = (fst);			\
                (fst)->cq_prev_l = (snd)->cq_prev_l;			\
                CIRCQ_INIT(snd);					\
        }								\
} while (/*CONSTCOND*/0)

#define CIRCQ_REMOVE(elem)						\
do {									\
        (elem)->cq_next_l->cq_prev_e = (elem)->cq_prev_e;		\
        (elem)->cq_prev_l->cq_next_e = (elem)->cq_next_e;		\
} while (/*CONSTCOND*/0)

#define CIRCQ_FIRST(list)	((list)->cq_next_e)
#define CIRCQ_NEXT(elem)	((elem)->cq_next_e)
#define CIRCQ_LAST(elem,list)	((elem)->cq_next_l == (list))
#define CIRCQ_EMPTY(list)	((list)->cq_next_l == (list))

SPLAY_HEAD(callout_tree, callout_impl);

struct callout_cpu {
	kmutex_t	*cc_lock;
	sleepq_t	cc_sleepq;
	u_int		cc_nwait;
	u_int		cc_ticks;
	lwp_t		*cc_lwp;
	callout_impl_t	*cc_active;
	struct evcnt	cc_ev_late;
	struct evcnt	cc_ev_block;
	struct callout_circq cc_todo;		/* Worklist */
	struct callout_circq cc_wheel[BUCKETS];	/* Queues of timeouts */
	char		cc_name1[12];
	char		cc_name2[12];
	struct cpu_info	*cc_cpu;
	struct callout_tree cc_tree;
	uint64_t	cc_armed;
#ifdef CLOCKINTR
	struct clockintr cc_event;
	bool		cc_event_bound;
	bool		cc_tickless;
	u_int		cc_idle_ticks;
	uint64_t	cc_idle_when;
	uint64_t	cc_idle_period;
	uint64_t	cc_busy[BUCKETS / 64];	/* possibly nonempty buckets */
#endif
};

#ifdef DDB
static struct callout_cpu ccb;
#endif

#ifndef CRASH /* _KERNEL */
static void	callout_softclock(void *);
static void	callout_wait(callout_impl_t *, void *, kmutex_t *);

static struct callout_cpu callout_cpu0 __cacheline_aligned;
static void *callout_sih __read_mostly;

SDT_PROBE_DEFINE2(sdt, kernel, callout, init,
    "struct callout *"/*ch*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE1(sdt, kernel, callout, destroy,
    "struct callout *"/*ch*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, setfunc,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE5(sdt, kernel, callout, schedule,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "int"/*ticks*/);
SDT_PROBE_DEFINE6(sdt, kernel, callout, migrate,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "struct cpu_info *"/*ocpu*/,
    "struct cpu_info *"/*ncpu*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, entry,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, return,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE5(sdt, kernel, callout, stop,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "bool"/*expired*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, halt,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE5(sdt, kernel, callout, halt__done,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "bool"/*expired*/);

syncobj_t callout_syncobj = {
	.sobj_name	= "callout",
	.sobj_flag	= SOBJ_SLEEPQ_SORTED,
	.sobj_boostpri  = PRI_KERNEL,
	.sobj_unsleep	= sleepq_unsleep,
	.sobj_changepri	= sleepq_changepri,
	.sobj_lendpri	= sleepq_lendpri,
	.sobj_owner	= syncobj_noowner,
};

static inline kmutex_t *
callout_lock(callout_impl_t *c)
{
	struct callout_cpu *cc;
	kmutex_t *lock;

	for (;;) {
		cc = c->c_cpu;
		lock = cc->cc_lock;
		mutex_spin_enter(lock);
		if (__predict_true(cc == c->c_cpu))
			return lock;
		mutex_spin_exit(lock);
	}
}

static int
callout_compare(callout_impl_t *c1, callout_impl_t *c2)
{

	if (c1->c_when != c2->c_when)
		return c1->c_when < c2->c_when ? -1 : 1;
	if (c1 != c2)
		return (uintptr_t)c1 < (uintptr_t)c2 ? -1 : 1;
	return 0;
}

SPLAY_PROTOTYPE(callout_tree, callout_impl, c_node, callout_compare)
SPLAY_GENERATE(callout_tree, callout_impl, c_node, callout_compare)

static void
callout_cpu_init_lists(struct callout_cpu *cc)
{
	int b;

	CIRCQ_INIT(&cc->cc_todo);
	for (b = 0; b < BUCKETS; b++)
		CIRCQ_INIT(&cc->cc_wheel[b]);
	SPLAY_INIT(&cc->cc_tree);
	cc->cc_armed = UINT64_MAX;
}

/*
 * The time callouts are scheduled in: nanoseconds of uptime, the
 * clock clockintr(9) keeps.
 */
uint64_t
callout_nsecuptime(void)
{
	struct timespec ts;

	nanouptime(&ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/* Ask cc's clockintr event for key (cc_lock held). */
static void
callout_event_arm(struct callout_cpu *cc, uint64_t key)
{

	KASSERT(mutex_owned(cc->cc_lock));
	cc->cc_armed = key;
#ifdef CLOCKINTR
	if (cc->cc_event_bound)
		clockintr_schedule(&cc->cc_event, key);
#endif
}

/*
 * The end of a soft interrupt, or a CPU's event being bound: the event
 * is due by the tree's head, or cancelled if the tree is empty.
 */
static void
callout_event_rearm(struct callout_cpu *cc)
{
	callout_impl_t *c;

	KASSERT(mutex_owned(cc->cc_lock));
	if ((c = SPLAY_MIN(callout_tree, &cc->cc_tree)) != NULL) {
		callout_event_arm(cc, c->c_when);
	} else if (cc->cc_armed != UINT64_MAX) {
		cc->cc_armed = UINT64_MAX;
#ifdef CLOCKINTR
		if (cc->cc_event_bound)
			clockintr_cancel(&cc->cc_event);
#endif
	}
	KASSERT(c == NULL || cc->cc_armed <= c->c_when);
}

/* Put a TIMED callout on cc's tree (cc_lock held). */
static void
callout_tree_insert(struct callout_cpu *cc, callout_impl_t *c)
{
	callout_impl_t *other __diagused;

	KASSERT(mutex_owned(cc->cc_lock));
	KASSERT(c->c_cpu == cc);
	KASSERT((c->c_flags & (CALLOUT_TIMED | CALLOUT_INTREE)) ==
	    CALLOUT_TIMED);
	c->c_flags |= CALLOUT_INTREE;
	other = SPLAY_INSERT(callout_tree, &cc->cc_tree, c);
	KASSERT(other == NULL);
}

/* Take a pending callout off the tree or its list (its CPU's lock held). */
static inline void
callout_unlink(callout_impl_t *c)
{

	KASSERT((c->c_flags & CALLOUT_PENDING) != 0);
	if ((c->c_flags & CALLOUT_INTREE) != 0) {
		SPLAY_REMOVE(callout_tree, &c->c_cpu->cc_tree, c);
		c->c_flags &= ~CALLOUT_INTREE;
	} else
		CIRCQ_REMOVE(&c->c_list);
}

/*
 * Move the callouts at the head of cc's tree whose deadline has
 * passed to the todo list.
 */
static bool
callout_tree_take_due(struct callout_cpu *cc, uint64_t now)
{
	callout_impl_t *c;
	bool took = false;

	KASSERT(mutex_owned(cc->cc_lock));
	while ((c = SPLAY_MIN(callout_tree, &cc->cc_tree)) != NULL &&
	    c->c_when <= now) {
		SPLAY_REMOVE(callout_tree, &cc->cc_tree, c);
		c->c_flags &= ~CALLOUT_INTREE;
		CIRCQ_INSERT(&c->c_list, &cc->cc_todo);
		took = true;
	}
	return took;
}

#ifdef CLOCKINTR
/* The clockintr event: the time tree's head is due. */
static void
callout_clockintr(struct clockrequest *cr, void *frame, void *arg)
{

	softint_schedule(callout_sih);
}

/*
 * For each CPU, once clockintr(9) has its queue: bind the CPU's event,
 * and arm it for anything scheduled by time before.
 */
void
callout_init_cpu_clockintr(struct cpu_info *ci)
{
	struct callout_cpu *cc = ci->ci_data.cpu_callout;

	clockintr_bind(&cc->cc_event, ci, callout_clockintr, cc);
	mutex_spin_enter(cc->cc_lock);
	cc->cc_event_bound = true;
	callout_event_rearm(cc);
	mutex_spin_exit(cc->cc_lock);
}

/*
 * Tickless idle.  A bit per bucket
 * says it may hold callouts: set when softclock puts one there,
 * cleared when the bucket is moved to the todo list or found empty.
 * An idle CPU looks for the first busy bucket its tick would move and
 * stops its hardclock until then (callout_idle_enter).  Its cc_ticks
 * stands still meanwhile; whoever needs the count current (a schedule
 * onto it, its soft interrupt, its waking) brings it up to the time
 * first (callout_wheel_catchup), moving the buckets the skipped ticks
 * would have moved.
 */
static inline void
callout_bucket_mark(struct callout_cpu *cc, u_int b)
{

	cc->cc_busy[b / 64] |= (uint64_t)1 << (b % 64);
}

static inline void
callout_bucket_move(struct callout_cpu *cc, u_int wheel, u_int time)
{
	u_int b = MASKWHEEL(wheel, time) + wheel * WHEELSIZE;

	CIRCQ_APPEND(&cc->cc_todo, &cc->cc_wheel[b]);
	cc->cc_busy[b / 64] &= ~((uint64_t)1 << (b % 64));
}

/*
 * The first busy bucket of a wheel, counting from index start, as an
 * offset from it; WHEELSIZE if none.  Empty buckets met on the way
 * lose their bit.
 */
static u_int
callout_wheel_busy(struct callout_cpu *cc, u_int wheel, u_int start)
{
	uint64_t *w = &cc->cc_busy[wheel * (WHEELSIZE / 64)];
	u_int off = 0, i = start, b, span, f;
	uint64_t m;

	while (off < WHEELSIZE) {
		b = i % 64;
		span = MIN(64 - b, WHEELSIZE - off);
		m = w[i / 64] >> b;
		if (span < 64)
			m &= ((uint64_t)1 << span) - 1;
		if (m == 0) {
			off += span;
			i = (i + span) % WHEELSIZE;
			continue;
		}
		f = ffs64(m) - 1;
		if (!CIRCQ_EMPTY(&cc->cc_wheel[wheel * WHEELSIZE + i + f]))
			return off + f;
		w[i / 64] &= ~((uint64_t)1 << (b + f));
	}
	return WHEELSIZE;
}

/*
 * How many ticks from cc_ticks the wheel first has work: the tick
 * that moves the first busy bucket.  0 if none within 2^31 ticks.
 */
static u_int
callout_wheel_next(struct callout_cpu *cc)
{
	u_int wheel, first, j, cur = cc->cc_ticks;
	uint64_t dist, best = UINT64_MAX;

	for (wheel = 0; wheel < BUCKETS / WHEELSIZE; wheel++) {
		u_int shift = wheel * WHEELBITS;

		/* The first tick past cur that moves this wheel. */
		first = wheel == 0 ? cur + 1 : ((cur >> shift) + 1) << shift;
		j = callout_wheel_busy(cc, wheel, MASKWHEEL(wheel, first));
		if (j == WHEELSIZE)
			continue;
		dist = (uint64_t)(first - cur) + ((uint64_t)j << shift);
		best = MIN(best, dist);
	}
	return best > INT_MAX ? 0 : (u_int)best;
}

/*
 * cc's tick count by now, its hardclock stopped: every hardclock due
 * by now counts.  Then the buckets those ticks would have moved go to
 * the todo list.  Returns whether any did.  cc_lock held.
 */
static bool
callout_wheel_catchup(struct callout_cpu *cc, uint64_t now)
{
	u_int wheel, cur, target, first, step, n, j;
	uint64_t skipped;
	bool moved = false;

	KASSERT(mutex_owned(cc->cc_lock));
	KASSERT(cc->cc_tickless);
	if (now < cc->cc_idle_when)
		return false;
	skipped = (now - cc->cc_idle_when) / cc->cc_idle_period + 1;
	target = cc->cc_idle_ticks + (u_int)MIN(skipped, INT_MAX);
	cur = cc->cc_ticks;
	if ((int)(target - cur) <= 0)
		return false;
	for (wheel = 0; wheel < BUCKETS / WHEELSIZE; wheel++) {
		u_int shift = wheel * WHEELBITS;

		step = 1U << shift;
		first = wheel == 0 ? cur + 1 : ((cur >> shift) + 1) << shift;
		if ((int)(first - target) > 0)
			break;
		n = (target - first) / step + 1;
		for (j = 0; j < MIN(n, WHEELSIZE); j++) {
			u_int b = MASKWHEEL(wheel, first + j * step) +
			    wheel * WHEELSIZE;

			if ((cc->cc_busy[b / 64] &
			    ((uint64_t)1 << (b % 64))) == 0)
				continue;
			moved |= !CIRCQ_EMPTY(&cc->cc_wheel[b]);
			MOVEBUCKET(cc, wheel, first + j * step);
		}
	}
	cc->cc_ticks = target;
	return moved;
}

/* The time of tick t on tickless cc's old hardclock grid. */
static uint64_t
callout_tick_time(struct callout_cpu *cc, u_int t)
{
	int k = (int)(t - cc->cc_idle_ticks);

	return cc->cc_idle_when + (uint64_t)(MAX(k, 1) - 1) *
	    cc->cc_idle_period;
}

/*
 * Before cc's tick count is used: up to now if cc is stopped, and its
 * hardclock pulled in at once if that moved callouts to do.
 */
static inline void
callout_cpu_current(struct callout_cpu *cc)
{

	if (__predict_false(cc->cc_tickless) &&
	    callout_wheel_catchup(cc, callout_nsecuptime()))
		clockintr_hardclock_pull(cc->cc_cpu, 0);
}

/*
 * A tick callout went on stopped cc's todo list, due at tick t: wake
 * cc by then to sort it.
 */
static inline void
callout_todo_wake(struct callout_cpu *cc, u_int t)
{

	if (__predict_false(cc->cc_tickless))
		clockintr_hardclock_pull(cc->cc_cpu, callout_tick_time(cc, t));
}

/*
 * The idle loop, at splsched, about to wait: stop the hardclock until
 * the wheel next needs it, if allowed (clockintr_idle_enter).
 */
void
callout_idle_enter(struct cpu_info *ci)
{
	struct callout_cpu *cc = ci->ci_data.cpu_callout;
	uint64_t when, period;

	mutex_spin_enter(cc->cc_lock);
	if (!cc->cc_tickless && cc->cc_event_bound &&
	    CIRCQ_EMPTY(&cc->cc_todo) && cc->cc_active == NULL &&
	    clockintr_hardclock_stop(callout_wheel_next(cc), &when,
	    &period)) {
		cc->cc_tickless = true;
		cc->cc_idle_ticks = cc->cc_ticks;
		cc->cc_idle_when = when;
		cc->cc_idle_period = period;
	}
	mutex_spin_exit(cc->cc_lock);
}

/*
 * The CPU is awake: from its hardclock's own event (cr), or the idle
 * loop as it leaves.  Bring the wheel up to now, start the hardclock
 * again at the next period, and account for those skipped.
 */
void
callout_idle_exit(struct cpu_info *ci, struct clockrequest *cr)
{
	struct callout_cpu *cc = ci->ci_data.cpu_callout;
	uint64_t now, next;
	bool todo;

	KASSERT(ci == curcpu());
	mutex_spin_enter(cc->cc_lock);
	/* Its own event finds it stopped; else it would not tick again. */
	KASSERT(cr == NULL || cc->cc_tickless);
	if (!cc->cc_tickless) {
		mutex_spin_exit(cc->cc_lock);
		return;
	}
	now = callout_nsecuptime();
	(void)callout_wheel_catchup(cc, now);
	if (now < cc->cc_idle_when)
		next = cc->cc_idle_when;
	else
		next = cc->cc_idle_when + ((now - cc->cc_idle_when) /
		    cc->cc_idle_period + 1) * cc->cc_idle_period;
	cc->cc_tickless = false;
	todo = !CIRCQ_EMPTY(&cc->cc_todo);
	const uint64_t skipped = clockintr_hardclock_restart(next, cr);
	mutex_spin_exit(cc->cc_lock);

	/* Wind once, outside the wheel lock. No work ran on idle ticks. */
	if (skipped != 0 && CPU_IS_PRIMARY(ci))
		tc_ticktock();
	heartbeat_resume();
	if (todo)
		softint_schedule(callout_sih);
}
#endif

/*
 * Check if the callout is currently running on an LWP that isn't curlwp.
 */
static inline bool
callout_running_somewhere_else(callout_impl_t *c, struct callout_cpu *cc)
{
	KASSERT(c->c_cpu == cc);

	return cc->cc_active == c && cc->cc_lwp != curlwp;
}

/*
 * callout_startup:
 *
 *	Initialize the callout facility, called at system startup time.
 *	Do just enough to allow callouts to be safely registered.
 */
void
callout_startup(void)
{
	struct callout_cpu *cc;

	KASSERT(curcpu()->ci_data.cpu_callout == NULL);

	cc = &callout_cpu0;
	cc->cc_lock = mutex_obj_alloc(MUTEX_DEFAULT, IPL_SCHED);
	callout_cpu_init_lists(cc);
	curcpu()->ci_data.cpu_callout = cc;
}

/*
 * callout_init_cpu:
 *
 *	Per-CPU initialization.
 */
/* Keep callout_t fixed.  Kernel modules embed it in their own objects. */
CTASSERT(sizeof(callout_impl_t) <= sizeof(callout_t));
CTASSERT(__alignof__(callout_impl_t) <= __alignof__(callout_t));

void
callout_init_cpu(struct cpu_info *ci)
{
	struct callout_cpu *cc;

	if ((cc = ci->ci_data.cpu_callout) == NULL) {
		cc = kmem_zalloc(sizeof(*cc), KM_SLEEP);
		cc->cc_lock = mutex_obj_alloc(MUTEX_DEFAULT, IPL_SCHED);
		callout_cpu_init_lists(cc);
	} else {
		/* Boot CPU, one time only. */
		callout_sih = softint_establish(SOFTINT_CLOCK | SOFTINT_MPSAFE,
		    callout_softclock, NULL);
		if (callout_sih == NULL)
			panic("callout_init_cpu (2)");
	}

	sleepq_init(&cc->cc_sleepq);

	snprintf(cc->cc_name1, sizeof(cc->cc_name1), "late/%u",
	    cpu_index(ci));
	evcnt_attach_dynamic(&cc->cc_ev_late, EVCNT_TYPE_MISC,
	    NULL, "callout", cc->cc_name1);

	snprintf(cc->cc_name2, sizeof(cc->cc_name2), "wait/%u",
	    cpu_index(ci));
	evcnt_attach_dynamic(&cc->cc_ev_block, EVCNT_TYPE_MISC,
	    NULL, "callout", cc->cc_name2);

	cc->cc_cpu = ci;
	ci->ci_data.cpu_callout = cc;
}

/*
 * callout_init:
 *
 *	Initialize a callout structure.  This must be quick, so we fill
 *	only the minimum number of fields.
 */
void
callout_init(callout_t *cs, u_int flags)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	struct callout_cpu *cc;

	KASSERT((flags & ~CALLOUT_FLAGMASK) == 0);

	SDT_PROBE2(sdt, kernel, callout, init,  cs, flags);

	cc = curcpu()->ci_data.cpu_callout;
	c->c_func = NULL;
	c->c_magic = CALLOUT_MAGIC;
	if (__predict_true((flags & CALLOUT_MPSAFE) != 0 && cc != NULL)) {
		c->c_flags = flags;
		c->c_cpu = cc;
		return;
	}
	c->c_flags = flags | CALLOUT_BOUND;
	c->c_cpu = &callout_cpu0;
}

/*
 * callout_destroy:
 *
 *	Destroy a callout structure.  The callout must be stopped.
 */
void
callout_destroy(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;

	SDT_PROBE1(sdt, kernel, callout, destroy,  cs);

	KASSERTMSG(c->c_magic == CALLOUT_MAGIC,
	    "callout %p: c_magic (%#x) != CALLOUT_MAGIC (%#x)",
	    c, c->c_magic, CALLOUT_MAGIC);
	/*
	 * It's not necessary to lock in order to see the correct value
	 * of c->c_flags.  If the callout could potentially have been
	 * running, the current thread should have stopped it.
	 */
	KASSERTMSG((c->c_flags & CALLOUT_PENDING) == 0,
	    "pending callout %p: c_func (%p) c_flags (%#x) destroyed from %p",
	    c, c->c_func, c->c_flags, __builtin_return_address(0));
	KASSERTMSG(!callout_running_somewhere_else(c, c->c_cpu),
	    "running callout %p: c_func (%p) c_flags (%#x) destroyed from %p",
	    c, c->c_func, c->c_flags, __builtin_return_address(0));
	c->c_magic = 0;
}

/*
 * callout_schedule_locked:
 *
 *	Schedule a callout to run.  The function and argument must
 *	already be set in the callout structure.  Must be called with
 *	callout_lock.
 */
static void
callout_schedule_locked(callout_impl_t *c, kmutex_t *lock, int to_ticks)
{
	struct callout_cpu *cc, *occ;
	int old_time;

	SDT_PROBE5(sdt, kernel, callout, schedule,
	    c, c->c_func, c->c_arg, c->c_flags, to_ticks);

	KASSERT(to_ticks >= 0);
	KASSERT(c->c_func != NULL);

	/* Initialize the time here, it won't change. */
	occ = c->c_cpu;
	c->c_flags &= ~(CALLOUT_FIRED | CALLOUT_INVOKING);

	/*
	 * If this timeout is already scheduled and now is moved
	 * earlier, reschedule it now.  Otherwise leave it in place
	 * and let it be rescheduled later.
	 */
	if ((c->c_flags & CALLOUT_PENDING) != 0) {
		/* Leave on existing CPU. */
		CALLOUT_CPU_CURRENT(occ);
		if (__predict_false((c->c_flags & CALLOUT_TIMED) != 0)) {
			/* From the time tree or the todo list to ticks. */
			callout_unlink(c);
			c->c_flags &= ~CALLOUT_TIMED;
			c->c_time = to_ticks + occ->cc_ticks;
			CIRCQ_INSERT(&c->c_list, &occ->cc_todo);
			CALLOUT_TODO_WAKE(occ, c->c_time);
			mutex_spin_exit(lock);
			return;
		}
		old_time = c->c_time;
		c->c_time = to_ticks + occ->cc_ticks;
		if (c->c_time - old_time < 0) {
			CIRCQ_REMOVE(&c->c_list);
			CIRCQ_INSERT(&c->c_list, &occ->cc_todo);
			CALLOUT_TODO_WAKE(occ, c->c_time);
		}
		mutex_spin_exit(lock);
		return;
	}

	c->c_flags &= ~CALLOUT_TIMED;
	cc = curcpu()->ci_data.cpu_callout;
	if ((c->c_flags & CALLOUT_BOUND) != 0 || cc == occ ||
	    occ->cc_active == c || !mutex_tryenter(cc->cc_lock)) {
		/* Leave on existing CPU. */
		CALLOUT_CPU_CURRENT(occ);
		c->c_time = to_ticks + occ->cc_ticks;
		c->c_flags |= CALLOUT_PENDING;
		CIRCQ_INSERT(&c->c_list, &occ->cc_todo);
		CALLOUT_TODO_WAKE(occ, c->c_time);
	} else {
		/* Move to this CPU. */
		c->c_cpu = cc;
		CALLOUT_CPU_CURRENT(cc);
		c->c_time = to_ticks + cc->cc_ticks;
		c->c_flags |= CALLOUT_PENDING;
		CIRCQ_INSERT(&c->c_list, &cc->cc_todo);
		CALLOUT_TODO_WAKE(cc, c->c_time);
		mutex_spin_exit(cc->cc_lock);
		SDT_PROBE6(sdt, kernel, callout, migrate,
		    c, c->c_func, c->c_arg, c->c_flags,
		    occ->cc_cpu, cc->cc_cpu);
	}
	mutex_spin_exit(lock);
}

/*
 * callout_reset:
 *
 *	Reset a callout structure with a new function and argument, and
 *	schedule it to run.
 */
void
callout_reset(callout_t *cs, int to_ticks, void (*func)(void *), void *arg)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT(func != NULL);

	lock = callout_lock(c);
	SDT_PROBE4(sdt, kernel, callout, setfunc,  cs, func, arg, c->c_flags);
	c->c_func = func;
	c->c_arg = arg;
	callout_schedule_locked(c, lock, to_ticks);
}

/*
 * callout_schedule:
 *
 *	Schedule a callout to run.  The function and argument must
 *	already be set in the callout structure.
 */
void
callout_schedule(callout_t *cs, int to_ticks)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	callout_schedule_locked(c, lock, to_ticks);
}

/* Schedule a callout at an absolute uptime deadline. */
void
callout_schedule_ns(callout_t *cs, uint64_t when)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	struct callout_cpu *cc, *occ;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	lock = callout_lock(c);
	occ = c->c_cpu;
	c->c_flags &= ~(CALLOUT_FIRED | CALLOUT_INVOKING);
	if ((c->c_flags & CALLOUT_PENDING) != 0) {
		callout_unlink(c);
		cc = occ;
	} else {
		cc = curcpu()->ci_data.cpu_callout;
		if ((c->c_flags & CALLOUT_BOUND) != 0 || cc == occ ||
		    occ->cc_active == c || !mutex_tryenter(cc->cc_lock))
			cc = occ;
		else
			c->c_cpu = cc;
	}
	c->c_flags |= CALLOUT_PENDING | CALLOUT_TIMED;
	c->c_when = when;
	callout_tree_insert(cc, c);
	if (when < cc->cc_armed)
		callout_event_arm(cc, when);
	if (cc != occ)
		mutex_spin_exit(cc->cc_lock);
	mutex_spin_exit(lock);
}

/*
 * callout_stop:
 *
 *	Try to cancel a pending callout.  It may be too late: the callout
 *	could be running on another CPU.  If called from interrupt context,
 *	the callout could already be in progress at a lower priority.
 */
bool
callout_stop(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool expired;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);

	if ((c->c_flags & CALLOUT_PENDING) != 0)
		callout_unlink(c);
	expired = ((c->c_flags & CALLOUT_FIRED) != 0);
	c->c_flags &= ~(CALLOUT_PENDING|CALLOUT_FIRED);

	SDT_PROBE5(sdt, kernel, callout, stop,
	    c, c->c_func, c->c_arg, c->c_flags, expired);

	mutex_spin_exit(lock);

	return expired;
}

/*
 * callout_halt:
 *
 *	Cancel a pending callout.  If in-flight, block until it completes.
 *	May not be called from a hard interrupt handler.  If the callout
 * 	can take locks, the caller of callout_halt() must not hold any of
 *	those locks, otherwise the two could deadlock.  If 'interlock' is
 *	non-NULL and we must wait for the callout to complete, it will be
 *	released and re-acquired before returning.
 */
bool
callout_halt(callout_t *cs, void *interlock)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT(!cpu_intr_p());
	KASSERT(interlock == NULL || mutex_owned(interlock));

	/* Fast path. */
	lock = callout_lock(c);
	SDT_PROBE4(sdt, kernel, callout, halt,
	    c, c->c_func, c->c_arg, c->c_flags);
	if ((c->c_flags & CALLOUT_PENDING) != 0)
		callout_unlink(c);
	c->c_flags &= ~(CALLOUT_PENDING|CALLOUT_FIRED);
	if (__predict_false(callout_running_somewhere_else(c, c->c_cpu))) {
		callout_wait(c, interlock, lock);
		return true;
	}
	SDT_PROBE5(sdt, kernel, callout, halt__done,
	    c, c->c_func, c->c_arg, c->c_flags, /*expired*/false);
	mutex_spin_exit(lock);
	return false;
}

/*
 * callout_wait:
 *
 *	Slow path for callout_halt().  Deliberately marked __noinline to
 *	prevent unneeded overhead in the caller.
 */
static void __noinline
callout_wait(callout_impl_t *c, void *interlock, kmutex_t *lock)
{
	struct callout_cpu *cc;
	struct lwp *l;
	kmutex_t *relock;
	int nlocks;

	l = curlwp;
	relock = NULL;
	for (;;) {
		/*
		 * At this point we know the callout is not pending, but it
		 * could be running on a CPU somewhere.  That can be curcpu
		 * in a few cases:
		 *
		 * - curlwp is a higher priority soft interrupt
		 * - the callout blocked on a lock and is currently asleep
		 * - the callout itself has called callout_halt() (nice!)
		 */
		cc = c->c_cpu;
		if (__predict_true(!callout_running_somewhere_else(c, cc)))
			break;

		/* It's running - need to wait for it to complete. */
		if (interlock != NULL) {
			/*
			 * Avoid potential scheduler lock order problems by
			 * dropping the interlock without the callout lock
			 * held; then retry.
			 */
			mutex_spin_exit(lock);
			mutex_exit(interlock);
			relock = interlock;
			interlock = NULL;
		} else {
			/* XXX Better to do priority inheritance. */
			KASSERT(l->l_wchan == NULL);
			cc->cc_nwait++;
			cc->cc_ev_block.ev_count++;
			nlocks = sleepq_enter(&cc->cc_sleepq, l, cc->cc_lock);
			sleepq_enqueue(&cc->cc_sleepq, cc, "callout",
			    &callout_syncobj, false);
			sleepq_block(0, false, &callout_syncobj, nlocks);
		}

		/*
		 * Re-lock the callout and check the state of play again.
		 * It's a common design pattern for callouts to re-schedule
		 * themselves so put a stop to it again if needed.
		 */
		lock = callout_lock(c);
		if ((c->c_flags & CALLOUT_PENDING) != 0)
			callout_unlink(c);
		c->c_flags &= ~(CALLOUT_PENDING|CALLOUT_FIRED);
	}

	SDT_PROBE5(sdt, kernel, callout, halt__done,
	    c, c->c_func, c->c_arg, c->c_flags, /*expired*/true);

	mutex_spin_exit(lock);
	if (__predict_false(relock != NULL))
		mutex_enter(relock);
}

#ifdef notyet
/*
 * callout_bind:
 *
 *	Bind a callout so that it will only execute on one CPU.
 *	The callout must be stopped, and must be MPSAFE.
 *
 *	XXX Disabled for now until it is decided how to handle
 *	offlined CPUs.  We may want weak+strong binding.
 */
void
callout_bind(callout_t *cs, struct cpu_info *ci)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	struct callout_cpu *cc;
	kmutex_t *lock;

	KASSERT((c->c_flags & CALLOUT_PENDING) == 0);
	KASSERT(c->c_cpu->cc_active != c);
	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT((c->c_flags & CALLOUT_MPSAFE) != 0);

	lock = callout_lock(c);
	cc = ci->ci_data.cpu_callout;
	c->c_flags |= CALLOUT_BOUND;
	if (c->c_cpu != cc) {
		/*
		 * Assigning c_cpu effectively unlocks the callout
		 * structure, as we don't hold the new CPU's lock.
		 * Issue memory barrier to prevent accesses being
		 * reordered.
		 */
		membar_exit();
		c->c_cpu = cc;
	}
	mutex_spin_exit(lock);
}
#endif

void
callout_setfunc(callout_t *cs, void (*func)(void *), void *arg)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT(func != NULL);

	lock = callout_lock(c);
	SDT_PROBE4(sdt, kernel, callout, setfunc,  cs, func, arg, c->c_flags);
	c->c_func = func;
	c->c_arg = arg;
	mutex_spin_exit(lock);
}

bool
callout_expired(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & CALLOUT_FIRED) != 0);
	mutex_spin_exit(lock);

	return rv;
}

bool
callout_active(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & (CALLOUT_PENDING|CALLOUT_FIRED)) != 0);
	mutex_spin_exit(lock);

	return rv;
}

bool
callout_pending(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & CALLOUT_PENDING) != 0);
	mutex_spin_exit(lock);

	return rv;
}

bool
callout_invoking(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & CALLOUT_INVOKING) != 0);
	mutex_spin_exit(lock);

	return rv;
}

void
callout_ack(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	c->c_flags &= ~CALLOUT_INVOKING;
	mutex_spin_exit(lock);
}

/*
 * callout_hardclock:
 *
 *	Called from hardclock() once every tick.  We schedule a soft
 *	interrupt if there is work to be done.
 */
void
callout_hardclock(void)
{
	struct callout_cpu *cc;
	int needsoftclock, ticks;

	cc = curcpu()->ci_data.cpu_callout;
	mutex_spin_enter(cc->cc_lock);

	ticks = ++cc->cc_ticks;

	MOVEBUCKET(cc, 0, ticks);
	if (MASKWHEEL(0, ticks) == 0) {
		MOVEBUCKET(cc, 1, ticks);
		if (MASKWHEEL(1, ticks) == 0) {
			MOVEBUCKET(cc, 2, ticks);
			if (MASKWHEEL(2, ticks) == 0)
				MOVEBUCKET(cc, 3, ticks);
		}
	}

	needsoftclock = !CIRCQ_EMPTY(&cc->cc_todo);

	/* Time callouts, where no clockintr event takes them. */
	if (__predict_false(!SPLAY_EMPTY(&cc->cc_tree)) &&
#ifdef CLOCKINTR
	    (!cc->cc_event_bound || !clockintr_active()) &&
#endif
	    callout_tree_take_due(cc, callout_nsecuptime()))
		needsoftclock = true;
	mutex_spin_exit(cc->cc_lock);

	if (needsoftclock)
		softint_schedule(callout_sih);
}

/*
 * callout_softclock:
 *
 *	Soft interrupt handler, scheduled above if there is work to
 * 	be done.  Callouts are made in soft interrupt context.
 */
static void
callout_softclock(void *v)
{
	callout_impl_t *c;
	struct callout_cpu *cc;
	void (*func)(void *);
	void *arg;
	int mpsafe, count, ticks, delta;
	uint64_t now;
	u_int flags __unused;
	lwp_t *l;

	l = curlwp;
	KASSERT(l->l_cpu == curcpu());
	cc = l->l_cpu->ci_data.cpu_callout;

	mutex_spin_enter(cc->cc_lock);
	cc->cc_lwp = l;
	now = callout_nsecuptime();
#ifdef CLOCKINTR
	/* An interrupt on a stopped CPU: its ticks by now first. */
	if (__predict_false(cc->cc_tickless))
		(void)callout_wheel_catchup(cc, now);
#endif
	(void)callout_tree_take_due(cc, now);
	while (!CIRCQ_EMPTY(&cc->cc_todo)) {
		c = CIRCQ_FIRST(&cc->cc_todo);
		KASSERT(c->c_magic == CALLOUT_MAGIC);
		KASSERT(c->c_func != NULL);
		KASSERT(c->c_cpu == cc);
		KASSERT((c->c_flags & CALLOUT_PENDING) != 0);
		KASSERT((c->c_flags & CALLOUT_FIRED) == 0);
		CIRCQ_REMOVE(&c->c_list);

		/*
		 * If due run it, otherwise put it back: a time callout
		 * on the tree, a tick callout into the right bucket.
		 */
		if (__predict_false((c->c_flags & CALLOUT_TIMED) != 0)) {
			if (c->c_when > now) {
				callout_tree_insert(cc, c);
				continue;
			}
		} else {
			ticks = cc->cc_ticks;
			delta = (int)((unsigned)c->c_time - (unsigned)ticks);
			if (delta > 0) {
				struct callout_circq *b =
				    BUCKET(cc, delta, c->c_time);

				CIRCQ_INSERT(&c->c_list, b);
#ifdef CLOCKINTR
				callout_bucket_mark(cc, b - cc->cc_wheel);
#endif
				continue;
			}
			if (delta < 0)
				cc->cc_ev_late.ev_count++;
		}
		KASSERT((c->c_flags & CALLOUT_TIMED) == 0 || c->c_when <= now);

		c->c_flags = (c->c_flags & ~CALLOUT_PENDING) |
		    (CALLOUT_FIRED | CALLOUT_INVOKING);
		mpsafe = (c->c_flags & CALLOUT_MPSAFE);
		func = c->c_func;
		arg = c->c_arg;
		cc->cc_active = c;
		flags = c->c_flags;

		mutex_spin_exit(cc->cc_lock);
		KASSERT(func != NULL);
		SDT_PROBE4(sdt, kernel, callout, entry,  c, func, arg, flags);
		if (__predict_false(!mpsafe)) {
			KERNEL_LOCK(1, NULL);
			(*func)(arg);
			KERNEL_UNLOCK_ONE(NULL);
		} else
			(*func)(arg);
		SDT_PROBE4(sdt, kernel, callout, return,  c, func, arg, flags);
		KASSERTMSG(l->l_blcnt == 0,
		    "callout %p func %p leaked %d biglocks",
		    c, func, l->l_blcnt);
		mutex_spin_enter(cc->cc_lock);

		/*
		 * We can't touch 'c' here because it might be
		 * freed already.  If LWPs waiting for callout
		 * to complete, awaken them.
		 */
		cc->cc_active = NULL;
		if ((count = cc->cc_nwait) != 0) {
			cc->cc_nwait = 0;
			/* sleepq_wake() drops the lock. */
			sleepq_wake(&cc->cc_sleepq, cc, count, cc->cc_lock);
			mutex_spin_enter(cc->cc_lock);
		}
	}
	callout_event_rearm(cc);
	cc->cc_lwp = NULL;
	mutex_spin_exit(cc->cc_lock);
}
#endif /* !CRASH */

#ifdef DDB
static void
db_show_callout_bucket(struct callout_cpu *cc, struct callout_circq *kbucket,
    struct callout_circq *bucket)
{
	callout_impl_t *c, ci;
	db_expr_t offset;
	const char *name;
	static char question[] = "?";
	int b;

	if (CIRCQ_LAST(bucket, kbucket))
		return;

	for (c = CIRCQ_FIRST(bucket); /*nothing*/; c = CIRCQ_NEXT(&c->c_list)) {
		db_read_bytes((db_addr_t)c, sizeof(ci), (char *)&ci);
		c = &ci;
		db_find_sym_and_offset((db_addr_t)(intptr_t)c->c_func, &name,
		    &offset);
		name = name ? name : question;
		b = (bucket - cc->cc_wheel);
		if (b < 0)
			b = -WHEELSIZE;
		db_printf("%9d %2d/%-4d %16lx  %s\n",
		    c->c_time - cc->cc_ticks, b / WHEELSIZE, b,
		    (u_long)c->c_arg, name);
		if (CIRCQ_LAST(&c->c_list, kbucket))
			break;
	}
}

void
db_show_callout(db_expr_t addr, bool haddr, db_expr_t count, const char *modif)
{
	struct callout_cpu *cc;
	struct cpu_info *ci;
	int b;

#ifndef CRASH
	db_printf("hardclock_ticks now: %d\n", getticks());
#endif
	db_printf("    ticks  wheel               arg  func\n");

	/*
	 * Don't lock the callwheel; all the other CPUs are paused
	 * anyhow, and we might be called in a circumstance where
	 * some other CPU was paused while holding the lock.
	 */
	for (ci = db_cpu_first(); ci != NULL; ci = db_cpu_next(ci)) {
		db_read_bytes((db_addr_t)ci +
		    offsetof(struct cpu_info, ci_data.cpu_callout),
		    sizeof(cc), (char *)&cc);
		db_read_bytes((db_addr_t)cc, sizeof(ccb), (char *)&ccb);
		db_show_callout_bucket(&ccb, &cc->cc_todo, &ccb.cc_todo);
	}
	for (b = 0; b < BUCKETS; b++) {
		for (ci = db_cpu_first(); ci != NULL; ci = db_cpu_next(ci)) {
			db_read_bytes((db_addr_t)ci +
			    offsetof(struct cpu_info, ci_data.cpu_callout),
			    sizeof(cc), (char *)&cc);
			db_read_bytes((db_addr_t)cc, sizeof(ccb), (char *)&ccb);
			db_show_callout_bucket(&ccb, &cc->cc_wheel[b],
			    &ccb.cc_wheel[b]);
		}
	}
}
#endif /* DDB */
