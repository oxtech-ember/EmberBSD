/*	$NetBSD$	*/

/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Origin: EmberBSD (AI-assisted); CPU load governor.
 *
 * No timer of its own runs while the demand is low: hardclock(9) already
 * stops on an idle CPU, and the demand is raised from it or from user input.
 * A callout runs only while the demand is high, once in each hold time.
 */

#ifdef _KERNEL_OPT
#include "opt_cpu_governor.h"
#endif

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/atomic.h>
#include <sys/callout.h>
#include <sys/cpu.h>
#include <sys/cpugov.h>
#include <sys/intr.h>
#include <sys/kernel.h>
#include <sys/lwp.h>
#include <sys/mutex.h>
#include <sys/once.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/workqueue.h>

#include <kern/subr_cpugov_policy.h>

#define	CPUGOV_NDOMAINS		8

/* How long the full speed stays after the load. */
#ifndef CPU_GOVERNOR_HOLD_MS
#define	CPU_GOVERNOR_HOLD_MS	1500
#endif

static struct {
	int		(*apply)(void *);
	void		*cookie;
} cpugov_domains[CPUGOV_NDOMAINS];
static u_int cpugov_ndomains;
static kmutex_t cpugov_lock;

static u_int cpugov_enabled;
static u_int cpugov_demand;		/* 1 while full speed is needed */
static u_int cpugov_last;		/* tick of the last load or input */
static u_int cpugov_up_ms = 10;
static u_int cpugov_hold_ms = CPU_GOVERNOR_HOLD_MS;
static u_int cpugov_window = 2;		/* up_ms in ticks */
static u_int cpugov_hold_ticks = 1;
static struct cpugov_history cpugov_history[MAXCPUS];

/* What asked for the latest raise: diagnostics only. */
static char cpugov_raiser[MAXCOMLEN + 1];
static u_int cpugov_by_input;
static u_int cpugov_input_raises;

/* Statistics of the raise latency, in microseconds. */
static u_int cpugov_trigger_us;
static u_int cpugov_raises;
static u_int cpugov_last_up_us;
static u_int cpugov_max_up_us;

static void *cpugov_sih;
static struct workqueue *cpugov_wq;
static struct work cpugov_work;
static u_int cpugov_queued;
static callout_t cpugov_down;
static callout_t cpugov_retry;		/* after a failed apply */
static int cpugov_retry_ticks;

static u_int
cpugov_microtime(void)
{
	struct timeval tv;

	microuptime(&tv);
	return (u_int)tv.tv_sec * 1000000U + (u_int)tv.tv_usec;
}

/* Run the domain callbacks in a thread. */
static void
cpugov_queue_apply(void)
{

	/* Publish the demand before the check of the queued work. */
	membar_sync();
	if (atomic_cas_uint(&cpugov_queued, 0, 1) == 0)
		workqueue_enqueue(cpugov_wq, &cpugov_work, NULL);
}

static void
cpugov_apply(struct work *wk, void *arg)
{
	static u_int reported;
	u_int i, n;

	/* Allow a new enqueue before the state is read. */
	atomic_store_relaxed(&cpugov_queued, 0);
	membar_sync();

	mutex_enter(&cpugov_lock);
	n = cpugov_ndomains;
	mutex_exit(&cpugov_lock);
	int error = 0;
	for (i = 0; i < n; i++) {
		if (cpugov_domains[i].apply(cpugov_domains[i].cookie) != 0)
			error = EIO;
	}

	/*
	 * The demand changes only on an edge.  Try a failed domain again,
	 * soon at first and then once a second.
	 */
	if (error != 0) {
		cpugov_retry_ticks = cpugov_retry_ticks == 0 ?
		    MAX(mstohz(10), 1) : MIN(cpugov_retry_ticks * 2, hz);
		callout_schedule(&cpugov_retry, cpugov_retry_ticks);
		return;
	}
	cpugov_retry_ticks = 0;

	/* The latency of the latest raise, once per raise. */
	const u_int raises = atomic_load_relaxed(&cpugov_raises);
	if (raises != reported && !cpugov_idle()) {
		reported = raises;
		cpugov_last_up_us = cpugov_microtime() -
		    atomic_load_relaxed(&cpugov_trigger_us);
		if (cpugov_last_up_us > cpugov_max_up_us)
			cpugov_max_up_us = cpugov_last_up_us;
	}
}

/* Raise the demand; scheduled by the hooks. */
static void
cpugov_softint(void *arg)
{

	if (atomic_load_relaxed(&cpugov_enabled) == 0 ||
	    atomic_cas_uint(&cpugov_demand, 0, 1) != 0)
		return;
	atomic_inc_uint(&cpugov_raises);
	if (atomic_swap_uint(&cpugov_by_input, 0) != 0)
		atomic_inc_uint(&cpugov_input_raises);
	callout_schedule(&cpugov_down, cpugov_hold_ticks);
	cpugov_queue_apply();
}

static void
cpugov_down_tick(void *arg)
{
	const u_int left = cpugov_policy_left(getticks(),
	    atomic_load_relaxed(&cpugov_last), cpugov_hold_ticks);

	if (left != 0) {
		callout_schedule(&cpugov_down, left);
		return;
	}
	/*
	 * A hook can store a new time and read the old demand meanwhile.
	 * Look again, so that a single input event is not lost.
	 */
	atomic_store_relaxed(&cpugov_demand, 0);
	membar_sync();
	const u_int again = cpugov_policy_left(getticks(),
	    atomic_load_relaxed(&cpugov_last), cpugov_hold_ticks);
	if (again != 0) {
		atomic_store_relaxed(&cpugov_demand, 1);
		callout_schedule(&cpugov_down, again);
		/* An apply can have seen the demand down meanwhile. */
		cpugov_queue_apply();
		return;
	}
	cpugov_queue_apply();
}

/* Full speed is needed; a NULL name says that user input asks for it. */
static void
cpugov_want(const char *who)
{

	atomic_store_relaxed(&cpugov_last, getticks());
	/* Pairs with the barrier of cpugov_down_tick(). */
	membar_sync();
	if (atomic_load_relaxed(&cpugov_demand) != 0)
		return;
	/* A busy tick does not take the label from a pending input. */
	if (who == NULL)
		atomic_store_relaxed(&cpugov_by_input, 1);
	if (who == NULL || atomic_load_relaxed(&cpugov_by_input) == 0)
		(void)strlcpy(cpugov_raiser, who != NULL ? who : "input",
		    sizeof(cpugov_raiser));
	atomic_store_relaxed(&cpugov_trigger_us, cpugov_microtime());
	kpreempt_disable();
	softint_schedule(cpugov_sih);
	kpreempt_enable();
}

void
cpugov_tick(struct cpu_info *ci, struct lwp *l, bool busy)
{

	if (__predict_true(atomic_load_acquire(&cpugov_enabled) == 0))
		return;
	const u_int window = atomic_load_relaxed(&cpugov_window);
	const u_int count = cpugov_policy_add(&cpugov_history[cpu_index(ci)],
	    getticks(), busy, window);

	if (cpugov_policy_busy(count, window,
	    atomic_load_relaxed(&cpugov_demand) != 0)) {
		/* This tick interrupted the thread: its name stays valid. */
		cpugov_want((l->l_flag & LW_SYSTEM) != 0 && l->l_name != NULL ?
		    l->l_name : l->l_proc->p_comm);
	}
}

void
cpugov_activity(void)
{

	if (atomic_load_acquire(&cpugov_enabled) != 0)
		cpugov_want(NULL);
}

bool
cpugov_idle(void)
{

	return atomic_load_relaxed(&cpugov_enabled) != 0 &&
	    atomic_load_relaxed(&cpugov_demand) == 0;
}

static void
cpugov_retry_tick(void *arg)
{

	cpugov_queue_apply();
}

static void
cpugov_set_ticks(void)
{

	/* At least two ticks: one busy sample says nothing about load. */
	atomic_store_relaxed(&cpugov_window,
	    MIN(MAX(mstohz(cpugov_up_ms), 2), CPUGOV_WINDOW_MAX));
	cpugov_hold_ticks = MAX(mstohz(cpugov_hold_ms), 1);
}

static int
cpugov_init(void)
{
	int error;

	mutex_init(&cpugov_lock, MUTEX_DEFAULT, IPL_NONE);
	callout_init(&cpugov_down, CALLOUT_MPSAFE);
	callout_setfunc(&cpugov_down, cpugov_down_tick, NULL);
	callout_init(&cpugov_retry, CALLOUT_MPSAFE);
	callout_setfunc(&cpugov_retry, cpugov_retry_tick, NULL);
	cpugov_sih = softint_establish(SOFTINT_CLOCK | SOFTINT_MPSAFE,
	    cpugov_softint, NULL);
	if (cpugov_sih == NULL)
		return ENOMEM;
	error = workqueue_create(&cpugov_wq, "cpugov", cpugov_apply, NULL,
	    PRI_SOFTBIO, IPL_SOFTCLOCK, WQ_MPSAFE);
	if (error != 0)
		return error;
	cpugov_set_ticks();
#ifdef CPU_GOVERNOR_DEFAULT_ON
	atomic_store_release(&cpugov_enabled, 1);
#endif
	return 0;
}

static ONCE_DECL(cpugov_once);

void
cpugov_register(int (*apply)(void *), void *cookie)
{

	if (RUN_ONCE(&cpugov_once, cpugov_init) != 0)
		return;
	mutex_enter(&cpugov_lock);
	if (cpugov_ndomains < CPUGOV_NDOMAINS) {
		cpugov_domains[cpugov_ndomains].apply = apply;
		cpugov_domains[cpugov_ndomains].cookie = cookie;
		cpugov_ndomains++;
	}
	mutex_exit(&cpugov_lock);
	cpugov_queue_apply();
}

static int
cpugov_sysctl_uint(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	u_int *var = rnode->sysctl_data;
	int error, value;

	value = *var;
	node = *rnode;
	node.sysctl_data = &value;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;

	if (var == &cpugov_enabled) {
		if (value != 0 && value != 1)
			return EINVAL;
		error = RUN_ONCE(&cpugov_once, cpugov_init);
		if (error != 0)
			return error;
		atomic_store_release(&cpugov_enabled, value);
		if (value == 0) {
			callout_halt(&cpugov_down, NULL);
			atomic_store_relaxed(&cpugov_demand, 0);
		}
		cpugov_queue_apply();
		return 0;
	}
	/* Up to one minute; the up window is also limited in ticks. */
	if (value < 1 || value > 60000)
		return EINVAL;
	*var = value;
	cpugov_set_ticks();
	return 0;
}

SYSCTL_SETUP(sysctl_cpugov_setup, "CPU load governor")
{
	const struct sysctlnode *node = NULL;
	static const struct {
		const char	*name;
		const char	*descr;
		u_int		*var;
		bool		writable;
	} nodes[] = {
		{ "enable", "Lower the CPU rate without load",
		    &cpugov_enabled, true },
		{ "up_ms", "Busy time that raises the rate",
		    &cpugov_up_ms, true },
		{ "hold_ms", "Quiet time before the rate drops",
		    &cpugov_hold_ms, true },
		{ "demand", "Full speed is needed now",
		    &cpugov_demand, false },
		{ "raises", "Raises since boot", &cpugov_raises, false },
		{ "input_raises", "Raises by user input",
		    &cpugov_input_raises, false },
		{ "last_up_us", "Latency of the latest raise",
		    &cpugov_last_up_us, false },
		{ "max_up_us", "Longest raise latency",
		    &cpugov_max_up_us, false },
	};
	unsigned n;

	sysctl_createv(clog, 0, NULL, &node, CTLFLAG_PERMANENT, CTLTYPE_NODE,
	    "cpugov", SYSCTL_DESCR("CPU load governor"), NULL, 0, NULL, 0,
	    CTL_KERN, CTL_CREATE, CTL_EOL);
	if (node == NULL)
		return;
	for (n = 0; n < __arraycount(nodes); n++) {
		sysctl_createv(clog, 0, &node, NULL,
		    nodes[n].writable ? CTLFLAG_READWRITE : 0, CTLTYPE_INT,
		    nodes[n].name, SYSCTL_DESCR(nodes[n].descr),
		    cpugov_sysctl_uint, 0, (void *)nodes[n].var, 0,
		    CTL_CREATE, CTL_EOL);
	}
	sysctl_createv(clog, 0, &node, NULL, 0, CTLTYPE_STRING,
	    "last_raiser",
	    SYSCTL_DESCR("Thread that was busy at the latest raise, or input"),
	    NULL, 0, cpugov_raiser, sizeof(cpugov_raiser),
	    CTL_CREATE, CTL_EOL);
}
