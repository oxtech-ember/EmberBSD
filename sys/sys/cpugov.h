/*	$NetBSD$	*/

/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Origin: EmberBSD (AI-assisted); CPU load governor.
 *
 * The governor decides whether the CPUs are needed at full speed.  Sustained
 * load on a CPU or user input raises the demand at once.  It ends after a
 * hold time without both.  Frequency drivers register a callback that applies
 * the demand; the callback runs in a thread and may sleep.  It returns an
 * error to be called again later.  The drivers keep the voltage order and
 * the thermal limits.
 */

#ifndef _SYS_CPUGOV_H_
#define _SYS_CPUGOV_H_

#ifdef _KERNEL

struct cpu_info;
struct lwp;

/* Register a frequency domain. */
void	cpugov_register(int (*)(void *), void *);
/* True when a domain may run at its idle rate. */
bool	cpugov_idle(void);
/* Hooks: hardclock(9) and user input. */
void	cpugov_tick(struct cpu_info *, struct lwp *, bool);
void	cpugov_activity(void);

#endif /* _KERNEL */

#endif /* !_SYS_CPUGOV_H_ */
