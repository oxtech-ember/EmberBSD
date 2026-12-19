/*	$NetBSD$	*/

/*
 * Copyright (c) 2020-2024 Scott Cheloha <cheloha@openbsd.org>
 * Copyright (c) 2026 The aiBSD contributors.
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Clock interrupts as per-CPU queues of events, after OpenBSD's
 * clockintr(9).  See kern_clockintr.c.
 */

#ifndef _SYS_CLOCKINTR_H_
#define _SYS_CLOCKINTR_H_

#include <sys/types.h>

/*
 * Lateness of dispatched events, by powers of two: bucket i counts
 * events that ran at least 2^(i+9) ns (i > 0) after their time, bucket 0
 * those under 1024 ns; the last bucket takes everything beyond.
 */
#define CLOCKINTR_NLATE	20

struct clockintr_stat {
	uint64_t cs_dispatched;		/* total time in dispatch (ns) */
	uint64_t cs_early;		/* dispatch calls with nothing due */
	uint64_t cs_earliness;		/* total earliness (ns) */
	uint64_t cs_lateness;		/* total lateness (ns) */
	uint64_t cs_prompt;		/* dispatch calls that ran events */
	uint64_t cs_run;		/* events run */
	uint64_t cs_spurious;		/* dispatch calls with nothing queued */
	uint64_t cs_kicks;		/* kicks sent to other CPUs */
	uint64_t cs_stops;		/* hardclocks stopped by idle CPUs */
	uint64_t cs_skipped;		/* hardclock periods skipped so */
	uint64_t cs_steps;		/* steps of waits beyond the timer */
	/*
	 * Events by lateness: [0] under 1024 ns, [b] from 2^(b+9) ns to
	 * twice that, the last one everything beyond.
	 */
	uint64_t cs_late[CLOCKINTR_NLATE];
};

#ifdef _KERNEL
#ifdef _KERNEL_OPT
#include "opt_clockintr.h"
#endif

#include <sys/condvar.h>
#include <sys/mutex.h>
#include <sys/queue.h>

struct clockqueue;
struct clockrequest;
struct cpu_info;

/* The longest a one-shot timer is set for, in ns. */
#define CLOCKINTR_MAXWAIT	10000000000ULL

/* nsecs (at most CLOCKINTR_MAXWAIT) as cycles at freq Hz, no overflow. */
static __inline uint64_t
clockintr_ns2cycles(uint64_t nsecs, uint64_t freq)
{

	return nsecs / 1000000000ULL * freq +
	    nsecs % 1000000000ULL * freq / 1000000000ULL;
}

/*
 * Machine-dependent interface: the CPU's one-shot timer.  rearm makes
 * it interrupt once, nsecs from now; trigger makes it interrupt as soon
 * as possible.  Both are called on the CPU the timer belongs to, with
 * the queue lock held.
 */
struct intrclock {
	const char *ic_name;		/* for kern.clockintr.intrclock */
	void *ic_cookie;
	void (*ic_rearm)(void *, uint64_t);
	void (*ic_trigger)(void *);
};

/*
 * A schedulable clock interrupt callback.
 *
 *	I	Immutable after clockintr_bind().
 *	q	Queue lock (cl_queue->cq_mtx).
 */
struct clockintr {
	uint64_t cl_expiration;				/* [q] when */
	TAILQ_ENTRY(clockintr) cl_alink;		/* [q] cq_all */
	TAILQ_ENTRY(clockintr) cl_plink;		/* [q] cq_pend */
	void *cl_arg;					/* [I] */
	void (*cl_func)(struct clockrequest *, void *, void *); /* [I] */
	struct clockqueue *cl_queue;			/* [I] */
	uint32_t cl_flags;				/* [q] CLST_* */
};

#define CLST_PENDING		0x00000001	/* on cq_pend */

/*
 * What a running callback may ask for: to run again (CR_RESCHEDULE at
 * cr_expiration).  Owned by the dispatching CPU.
 */
struct clockrequest {
	uint64_t cr_expiration;
	struct clockqueue *cr_queue;
	uint32_t cr_flags;
};

#define CR_RESCHEDULE		0x00000001

/*
 * Per-CPU state.
 *
 *	I	Immutable after initialization.
 *	o	Owned by the queue's CPU.
 *	q	Queue lock.
 */
struct clockqueue {
	struct clockrequest cq_request;	/* [o] */
	kmutex_t cq_mtx;		/* spin, IPL_SCHED */
	kcondvar_t cq_cv;		/* [q] barrier waits */
	uint64_t cq_uptime;		/* [o] cached uptime */
	uint64_t cq_armed;		/* [q] deadline programmed, or 0 */
	TAILQ_HEAD(, clockintr) cq_all;	/* [q] bound events */
	TAILQ_HEAD(, clockintr) cq_pend;/* [q] pending, by expiration */
	struct clockintr *cq_running;	/* [q] callback running */
	struct clockintr cq_hardclock;	/* [o] hardclock(9) */
	struct intrclock cq_intrclock;	/* [I] the CPU's timer */
	struct cpu_info *cq_cpu;	/* [I] */
	struct clockintr_stat cq_stat;	/* [o] */
	volatile uint32_t cq_gen;	/* [o] cq_stat generation */
	volatile uint32_t cq_dispatch;	/* [o] dispatch running */
	uint32_t cq_flags;		/* [q] CQ_* */
	uint64_t cq_idle_when;		/* [q] first hardclock skipped */
	uint64_t cq_timer;		/* [q] when the timer is set for */
};

#define CQ_INIT			0x00000001	/* initialized */
#define CQ_INTRCLOCK		0x00000002	/* timer installed */
#define CQ_IGNORE_REQUEST	0x00000004	/* drop the running request */
#define CQ_NEED_WAKEUP		0x00000008	/* a barrier waits */
#define CQ_DISPATCHING		0x00000010	/* dispatch will rearm */
#define CQ_TICKLESS		0x00000020	/* idle, hardclock stopped */

/* Machine-dependent code. */
void clockintr_cpu_init(const struct intrclock *);
int clockintr_dispatch(void *);
void clockintr_trigger(void);
bool clockintr_active(void);
bool clockintr_ticks(u_int *);
void clockintr_timecounter_changed(void);

/* Machine-independent code. */
void clockintr_init(void);
void clockintr_init_cpu(struct cpu_info *);
uint64_t clockintr_advance(struct clockintr *, uint64_t);
void clockintr_bind(struct clockintr *, struct cpu_info *,
    void (*)(struct clockrequest *, void *, void *), void *);
void clockintr_cancel(struct clockintr *);
void clockintr_schedule(struct clockintr *, uint64_t);
void clockintr_stagger(struct clockintr *, uint64_t, uint32_t, uint32_t);
void clockintr_unbind(struct clockintr *, uint32_t);
uint64_t clockrequest_advance(struct clockrequest *, uint64_t);
uint64_t clockintr_nsecuptime(void);


/* Tickless idle. */
void clockintr_idle_enter(void);
void clockintr_idle_exit(void);
#ifdef MULTIPROCESSOR
struct clockintr_wakeup {
	void (*cw_program)(void *, uint64_t);	/* Zero cancels. */
	void *cw_cookie;
};
bool clockintr_wakeup_register(const struct clockintr_wakeup *);
bool clockintr_wakeup_available(void);
uint64_t clockintr_idle_delegate(struct clockintr *, uint64_t);
void clockintr_idle_reclaim(struct clockintr *);
#endif
bool clockintr_hardclock_stop(u_int, uint64_t *, uint64_t *);
uint64_t clockintr_hardclock_restart(uint64_t, struct clockrequest *);
void clockintr_hardclock_pull(struct cpu_info *, uint64_t);
#ifdef CLOCKINTR
uint64_t clockintr_cp_idle(struct cpu_info *);
#else
#define clockintr_cp_idle(ci) ((ci)->ci_schedstate.spc_cp_time[CP_IDLE])
#endif
bool hardclock_can_stop(struct cpu_info *);

#define CL_BARRIER	0x00000001	/* wait for a running callback */
#define CL_FLAG_MASK	0x00000001

#endif /* _KERNEL */

#endif /* !_SYS_CLOCKINTR_H_ */
