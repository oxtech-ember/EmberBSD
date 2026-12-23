/*	$NetBSD$	*/

/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Origin: EmberBSD (AI-assisted); decisions of the CPU load governor.
 * Pure arithmetic, so that a host test can check it.
 */

#ifndef _KERN_SUBR_CPUGOV_POLICY_H_
#define _KERN_SUBR_CPUGOV_POLICY_H_

#include <sys/types.h>
/* popcount32(3): <sys/systm.h> in the kernel, <strings.h> in a program. */

/* The longest window that the history of one CPU holds, in ticks. */
#define	CPUGOV_WINDOW_MAX	32

struct cpugov_history {
	uint32_t	busy;		/* bit 0: the latest tick */
	uint32_t	tick;		/* tick counter of bit 0 */
};

/*
 * Add one clock tick of a CPU and count the busy ticks in the window.  A CPU
 * that slept without a tick leaves a gap in the counter; the gap is idle time.
 */
static inline u_int
cpugov_policy_add(struct cpugov_history *h, uint32_t now, bool busy,
    u_int window)
{
	const uint32_t gap = now - h->tick;

	h->busy = gap < CPUGOV_WINDOW_MAX ? h->busy << gap : 0;
	h->busy |= busy;
	h->tick = now;
	return popcount32(h->busy &
	    (UINT32_MAX >> (CPUGOV_WINDOW_MAX - window)));
}

/*
 * True when the count of busy ticks asks for full speed.  Three quarters of
 * the window raise the demand; half of it keeps a demand that is up.
 */
static inline bool
cpugov_policy_busy(u_int count, u_int window, bool demand)
{

	return demand ? count * 2 >= window : count * 4 >= window * 3;
}

/*
 * Ticks left until the demand ends, or 0 when the hold time has passed.
 * The tick counter may wrap.
 */
static inline u_int
cpugov_policy_left(u_int now, u_int last, u_int hold_ticks)
{
	const u_int quiet = now - last;

	return quiet >= hold_ticks ? 0 : hold_ticks - quiet;
}

#endif /* !_KERN_SUBR_CPUGOV_POLICY_H_ */
