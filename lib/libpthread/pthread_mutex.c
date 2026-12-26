/*	$NetBSD: pthread_mutex.c,v 1.84 2026/05/06 09:03:08 yamt Exp $	*/

/*-
 * Copyright (c) 2001, 2003, 2006, 2007, 2008, 2020 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Nathan J. Williams, by Jason R. Thorpe, and by Andrew Doran.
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
 * To track threads waiting for mutexes to be released, we use lockless
 * lists built on atomic operations and memory barriers.
 *
 * A simple spinlock would be faster and make the code easier to
 * follow, but spinlocks are problematic in userspace.  If a thread is
 * preempted by the kernel while holding a spinlock, any other thread
 * attempting to acquire that spinlock will needlessly busy wait.
 *
 * There is no good way to know that the holding thread is no longer
 * running, nor to request a wake-up once it has begun running again.
 * Of more concern, threads in the SCHED_FIFO class do not have a
 * limited time quantum and so could spin forever, preventing the
 * thread holding the spinlock from getting CPU time: it would never
 * be released.
 */

#include <sys/cdefs.h>
__RCSID("$NetBSD: pthread_mutex.c,v 1.84 2026/05/06 09:03:08 yamt Exp $");

/* Need to use libc-private names for atomic operations. */
#include "../../common/lib/libc/atomic/atomic_op_namespace.h"

#include <sys/types.h>
#include <sys/lwpctl.h>
#include <sys/sched.h>
#include <sys/lock.h>

#include <errno.h>
#include <limits.h>
#include <sched.h>
#include <stdbool.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <stdio.h>

#include "pthread.h"
#include "pthread_int.h"
#include "reentrant.h"
#include "futex_private.h"

/* Low bits in ptm_owner hold mutex state; high bits hold the owner. */
#define	MUTEX_ROBUST_BIT		((uintptr_t)0x01)
#define	MUTEX_RECURSIVE_BIT		((uintptr_t)0x02)
#define	MUTEX_FUTEX_BIT			((uintptr_t)0x04)
#define	MUTEX_PROTECT_BIT		((uintptr_t)0x08)
#define	MUTEX_THREAD			((uintptr_t)~0x0f)

#define	MUTEX_ROBUST(x)			((uintptr_t)(x) & MUTEX_ROBUST_BIT)
#define	MUTEX_RECURSIVE(x)		((uintptr_t)(x) & MUTEX_RECURSIVE_BIT)
#define	MUTEX_FUTEX(x)			((uintptr_t)(x) & MUTEX_FUTEX_BIT)
#define	MUTEX_PROTECT(x)		((uintptr_t)(x) & MUTEX_PROTECT_BIT)
#define	MUTEX_OWNER(x)			((uintptr_t)(x) & MUTEX_THREAD)

/*
 * A robust or process-shared mutex keeps only flags in ptm_owner.
 * Its futex word holds the LWP ID, FUTEX_WAITERS and FUTEX_OWNER_DIED.
 * A robust mutex uses ptm_waiters for the list link and the high bit
 * of ptm_recursed to record that the owner must repair the data.
 */
#define	MUTEX_WORD(ptm)			\
    ((volatile unsigned int *)&(ptm)->ptm_futex)
/* With no owner, FUTEX_WAITERS also requests a wake-all on exit. */
#define	MUTEX_NOTRECOVERABLE		((unsigned int)FUTEX_WAITERS)
#define	MUTEX_INCONSISTENT		0x80000000U
#define	MUTEX_RECURSED(ptm)		((ptm)->ptm_recursed & ~MUTEX_INCONSISTENT)

/* Attribute bits beyond type, protocol and ceiling. */
#define	MUTEXATTR_ROBUST		((uintptr_t)0x01000000)
#define	MUTEXATTR_PSHARED		((uintptr_t)0x02000000)

#define	MUTEX_GET_TYPE(x)		\
    ((int)(((uintptr_t)(x) & 0x000000ff) >> 0))
#define	MUTEX_SET_TYPE(x, t) 		\
    (x) = (void *)(((uintptr_t)(x) & ~0x000000ff) | ((t) << 0))
#define	MUTEX_GET_PROTOCOL(x)		\
    ((int)(((uintptr_t)(x) & 0x0000ff00) >> 8))
#define	MUTEX_SET_PROTOCOL(x, p)	\
    (x) = (void *)(((uintptr_t)(x) & ~0x0000ff00) | ((p) << 8))
#define	MUTEX_GET_CEILING(x)		\
    ((int)(((uintptr_t)(x) & 0x00ff0000) >> 16))
#define	MUTEX_SET_CEILING(x, c)	\
    (x) = (void *)(((uintptr_t)(x) & ~0x00ff0000) | ((c) << 16))

#if __GNUC_PREREQ__(3, 0)
#define	NOINLINE		__attribute ((noinline))
#else
#define	NOINLINE		/* nothing */
#endif

static void	pthread__mutex_wakeup(pthread_t, struct pthread__waiter *);
static int	pthread__mutex_lock_slow(pthread_mutex_t *, clockid_t,
    const struct timespec *);
static int	pthread__mutex_futex_lock(pthread_mutex_t *, uintptr_t,
    clockid_t, const struct timespec *, bool);
static int	pthread__mutex_futex_unlock(pthread_mutex_t *, uintptr_t);
static void	pthread__mutex_pause(void);

int		_pthread_mutex_held_np(pthread_mutex_t *);
pthread_t	_pthread_mutex_owner_np(pthread_mutex_t *);

__weak_alias(pthread_mutex_held_np,_pthread_mutex_held_np)
__weak_alias(pthread_mutex_owner_np,_pthread_mutex_owner_np)

__strong_alias(__libc_mutex_init,pthread_mutex_init)
__strong_alias(__libc_mutex_lock,pthread_mutex_lock)
__strong_alias(__libc_mutex_trylock,pthread_mutex_trylock)
__strong_alias(__libc_mutex_unlock,pthread_mutex_unlock)
__strong_alias(__libc_mutex_destroy,pthread_mutex_destroy)

__strong_alias(__libc_mutexattr_init,pthread_mutexattr_init)
__strong_alias(__libc_mutexattr_destroy,pthread_mutexattr_destroy)
__strong_alias(__libc_mutexattr_settype,pthread_mutexattr_settype)

int
pthread_mutex_init(pthread_mutex_t *ptm, const pthread_mutexattr_t *attr)
{
	uintptr_t attrval = 0, flags = 0;

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr == NULL || attr->ptma_magic == _PT_MUTEXATTR_MAGIC);
	if (attr != NULL)
		attrval = (uintptr_t)attr->ptma_private;

	if (MUTEX_GET_TYPE(attrval) == PTHREAD_MUTEX_ERRORCHECK)
		__cpu_simple_lock_set(&ptm->ptm_errorcheck);
	else
		__cpu_simple_lock_clear(&ptm->ptm_errorcheck);
	if (MUTEX_GET_TYPE(attrval) == PTHREAD_MUTEX_RECURSIVE)
		flags |= MUTEX_RECURSIVE_BIT;
	if (MUTEX_GET_PROTOCOL(attrval) == PTHREAD_PRIO_PROTECT)
		flags |= MUTEX_PROTECT_BIT;
	if (attrval & MUTEXATTR_ROBUST)
		flags |= MUTEX_ROBUST_BIT;
	if (attrval & (MUTEXATTR_ROBUST | MUTEXATTR_PSHARED))
		flags |= MUTEX_FUTEX_BIT;

	ptm->ptm_owner = (void *)flags;
	ptm->ptm_waiters = NULL;
	ptm->ptm_recursed = 0;
	ptm->ptm_ceiling = MUTEX_GET_CEILING(attrval);
	ptm->ptm_futex = 0;
	membar_producer();
	ptm->ptm_magic = _PT_MUTEX_MAGIC;

	return 0;
}

int
pthread_mutex_destroy(pthread_mutex_t *ptm)
{

	if (__predict_false(__uselibcstub))
		return __libc_mutex_destroy_stub(ptm);

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);
	pthread__error(EBUSY, "Destroying locked mutex",
	    MUTEX_OWNER(ptm->ptm_owner) == 0);
	if (MUTEX_FUTEX(ptm->ptm_owner)) {
		unsigned int v = *MUTEX_WORD(ptm);

		pthread__error(EBUSY, "Destroying locked mutex",
		    (v & FUTEX_TID_MASK) == 0);
	}

	ptm->ptm_magic = _PT_MUTEX_DEAD;
	return 0;
}

int
pthread_mutex_lock(pthread_mutex_t *ptm)
{
	pthread_t self;
	void *val;

	if (__predict_false(__uselibcstub))
		return __libc_mutex_lock_stub(ptm);

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

	self = pthread__self();
	val = atomic_cas_ptr(&ptm->ptm_owner, NULL, self);
	if (__predict_true(val == NULL)) {
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
		membar_enter();
#endif
		return 0;
	}
	return pthread__mutex_lock_slow(ptm, CLOCK_REALTIME, NULL);
}

int
pthread_mutex_timedlock(pthread_mutex_t *ptm, const struct timespec *ts)
{

	return pthread_mutex_clocklock(ptm, CLOCK_REALTIME, ts);
}

int
pthread_mutex_clocklock(pthread_mutex_t *__restrict ptm, clockid_t clock,
    const struct timespec *__restrict ts)
{
	pthread_t self;
	void *val;

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

	if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)
		return EINVAL;

	self = pthread__self();
	val = atomic_cas_ptr(&ptm->ptm_owner, NULL, self);
	if (__predict_true(val == NULL)) {
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
		membar_enter();
#endif
		return 0;
	}
	return pthread__mutex_lock_slow(ptm, clock, ts);
}

/* We want function call overhead. */
NOINLINE static void
pthread__mutex_pause(void)
{

	pthread__smt_pause();
}

/*
 * Spin while the holder is running.  'lwpctl' gives us the true
 * status of the thread.
 */
NOINLINE static void *
pthread__mutex_spin(pthread_mutex_t *ptm, pthread_t owner)
{
	pthread_t thread;
	unsigned int count, i;

	for (count = 2;; owner = ptm->ptm_owner) {
		thread = (pthread_t)MUTEX_OWNER(owner);
		if (thread == NULL)
			break;
		if (thread->pt_lwpctl->lc_curcpu == LWPCTL_CPU_NONE)
			break;
		if (count < 128)
			count += count;
		for (i = count; i != 0; i--)
			pthread__mutex_pause();
	}

	return owner;
}

/* Only validate the deadline when the call must wait. */
static inline bool
pthread__mutex_bad_timeout(const struct timespec *ts)
{

	return ts != NULL && (unsigned long)ts->tv_nsec >= 1000000000UL;
}

NOINLINE static int
pthread__mutex_lock_slow(pthread_mutex_t *ptm, clockid_t clock,
    const struct timespec *ts)
{
	void *newval, *owner, *next;
	struct pthread__waiter waiter;
	pthread_t self;
	int serrno;
	int error;

	owner = ptm->ptm_owner;
	if (MUTEX_FUTEX(owner))
		return pthread__mutex_futex_lock(ptm, (uintptr_t)owner, clock,
		    ts, false);
	self = pthread__self();
	serrno = errno;

	pthread__assert(self->pt_lid != 0);

	/* Recursive or errorcheck? */
	if (MUTEX_OWNER(owner) == (uintptr_t)self) {
		if (MUTEX_RECURSIVE(owner)) {
			if (ptm->ptm_recursed == INT_MAX)
				return EAGAIN;
			ptm->ptm_recursed++;
			return 0;
		}
		if (__SIMPLELOCK_LOCKED_P(&ptm->ptm_errorcheck))
			return EDEADLK;
	}

	/* priority protect */
	if (MUTEX_PROTECT(owner) && _sched_protect(ptm->ptm_ceiling) == -1) {
		error = errno;
		errno = serrno;
		return error;
	}

	for (;;) {
		/* If it has become free, try to acquire it again. */
		if (MUTEX_OWNER(owner) == 0) {
			newval = (void *)((uintptr_t)self | (uintptr_t)owner);
			next = atomic_cas_ptr(&ptm->ptm_owner, owner, newval);
			if (__predict_false(next != owner)) {
				owner = next;
				continue;
			}
			errno = serrno;
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
			membar_enter();
#endif
			return 0;
		} else if (ts == NULL && MUTEX_OWNER(owner) != (uintptr_t)self) {
			/* Spinning does not check a deadline. */
			owner = pthread__mutex_spin(ptm, owner);
			if (MUTEX_OWNER(owner) == 0) {
				continue;
			}
		}

		if (pthread__mutex_bad_timeout(ts)) {
			if (MUTEX_PROTECT(owner))
				(void)_sched_protect(-1);
			errno = serrno;
			return EINVAL;
		}

		/*
		 * Nope, still held.  Add thread to the list of waiters.
		 * Issue a memory barrier to ensure stores to 'waiter'
		 * are visible before we enter the list.
		 */
		waiter.next = ptm->ptm_waiters;
		waiter.lid = self->pt_lid;
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
		membar_producer();
#endif
		next = atomic_cas_ptr(&ptm->ptm_waiters, waiter.next, &waiter);
		if (next != waiter.next) {
			owner = ptm->ptm_owner;
			continue;
		}

		/*
		 * If the mutex has become free since entering self onto the
		 * waiters list, need to wake everybody up (including self)
		 * and retry.  It's possible to race with an unlocking
		 * thread, so self may have already been awoken.
		 */
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
		membar_enter();
#endif
		if (MUTEX_OWNER(ptm->ptm_owner) == 0) {
			pthread__mutex_wakeup(self,
			    atomic_swap_ptr(&ptm->ptm_waiters, NULL));
		}

		/*
		 * We must not proceed until told that we are no longer
		 * waiting (via waiter.lid being set to zero).  Otherwise
		 * it's unsafe to re-enter "waiter" onto the waiters list.
		 */
		while (waiter.lid != 0) {
			error = _lwp_park(clock, TIMER_ABSTIME,
			    __UNCONST(ts), 0, NULL, NULL);
			if (error < 0 && errno == ETIMEDOUT) {
				/* Remove self from waiters list */
				pthread__mutex_wakeup(self,
				    atomic_swap_ptr(&ptm->ptm_waiters, NULL));

				/*
				 * Might have raced with another thread to
				 * do the wakeup.  In any case there will be
				 * a wakeup for sure.  Eat it and wait for
				 * waiter.lid to clear.
				 */
				while (waiter.lid != 0) {
					(void)_lwp_park(CLOCK_MONOTONIC, 0,
					    NULL, 0, NULL, NULL);
				}

				/* Priority protect */
				if (MUTEX_PROTECT(owner))
					(void)_sched_protect(-1);
				errno = serrno;
				return ETIMEDOUT;
			}
		}
		owner = ptm->ptm_owner;
	}
}

int
pthread_mutex_trylock(pthread_mutex_t *ptm)
{
	pthread_t self;
	void *val, *new, *next;
	int serrno;

	if (__predict_false(__uselibcstub))
		return __libc_mutex_trylock_stub(ptm);

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

	self = pthread__self();
	val = atomic_cas_ptr(&ptm->ptm_owner, NULL, self);
	if (__predict_true(val == NULL)) {
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
		membar_enter();
#endif
		return 0;
	}

	if (MUTEX_FUTEX(val))
		return pthread__mutex_futex_lock(ptm, (uintptr_t)val,
		    CLOCK_REALTIME, NULL, true);

	serrno = errno;
	while (MUTEX_OWNER(val) == 0) {
		if (MUTEX_PROTECT(val) &&
		    _sched_protect(ptm->ptm_ceiling) == -1) {
			int error = errno;

			errno = serrno;
			return error;
		}
		new = (void *)((uintptr_t)self | (uintptr_t)val);
		next = atomic_cas_ptr(&ptm->ptm_owner, val, new);
		if (__predict_true(next == val)) {
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
			membar_enter();
#endif
			errno = serrno;
			return 0;
		}
		if (MUTEX_PROTECT(val))
			(void)_sched_protect(-1);
		if (MUTEX_FUTEX(next)) {
			errno = serrno;
			return EBUSY;
		}
		val = next;
	}

	if (MUTEX_RECURSIVE(val)) {
		if (MUTEX_OWNER(val) == (uintptr_t)self) {
			if (ptm->ptm_recursed == INT_MAX)
				return EAGAIN;
			ptm->ptm_recursed++;
			return 0;
		}
	}

	errno = serrno;
	return EBUSY;
}

int
pthread_mutex_unlock(pthread_mutex_t *ptm)
{
	pthread_t self;
	void *val, *newval;
	int error;

	if (__predict_false(__uselibcstub))
		return __libc_mutex_unlock_stub(ptm);

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

#ifndef PTHREAD__ATOMIC_IS_MEMBAR
	membar_exit();
#endif
	error = 0;
	self = pthread__self();
	newval = NULL;

	val = atomic_cas_ptr(&ptm->ptm_owner, self, newval);
	if (__predict_false(MUTEX_FUTEX(val)))
		return pthread__mutex_futex_unlock(ptm, (uintptr_t)val);
	if (__predict_false(val != self)) {
		bool weown = (MUTEX_OWNER(val) == (uintptr_t)self);
		if (__SIMPLELOCK_LOCKED_P(&ptm->ptm_errorcheck)) {
			if (!weown) {
				error = EPERM;
				newval = val;
			} else {
				newval = (pthread_t)((uintptr_t)val & ~MUTEX_THREAD);
			}
		} else if (MUTEX_RECURSIVE(val)) {
			if (!weown) {
				error = EPERM;
				newval = val;
			} else if (ptm->ptm_recursed) {
				ptm->ptm_recursed--;
				newval = val;
			} else {
				newval = (pthread_t)((uintptr_t)val & ~MUTEX_THREAD);
			}
		} else {
			pthread__error(EPERM,
			    "Unlocking unlocked mutex", (val != NULL));
			pthread__error(EPERM,
			    "Unlocking mutex owned by another thread", weown);
			newval = (pthread_t)((uintptr_t)val & ~MUTEX_THREAD);
		}

		/*
		 * Release the mutex.  If there appear to be waiters, then
		 * wake them up.
		 */
		if (newval != val) {
			val = atomic_swap_ptr(&ptm->ptm_owner, newval);
			if (__predict_false(MUTEX_PROTECT(val))) {
				/* restore elevated priority */
				(void)_sched_protect(-1);
			}
		}
	}

	/*
	 * Finally, wake any waiters and return.
	 */
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
	membar_enter();
#endif
	if (MUTEX_OWNER(newval) == 0 && ptm->ptm_waiters != NULL) {
		pthread__mutex_wakeup(self,
		    atomic_swap_ptr(&ptm->ptm_waiters, NULL));
	}
	return error;
}

/*
 * pthread__mutex_wakeup: unpark threads waiting for us
 */

static void
pthread__mutex_wakeup(pthread_t self, struct pthread__waiter *cur)
{
	lwpid_t lids[PTHREAD__UNPARK_MAX];
	const size_t mlid = pthread__unpark_max;
	struct pthread__waiter *next;
	size_t nlid;

	/*
	 * Pull waiters from the queue and add to our list.  Use a memory
	 * barrier to ensure that we safely read the value of waiter->next
	 * before the awoken thread sees waiter->lid being cleared.
	 */
	membar_datadep_consumer(); /* for alpha */
	for (nlid = 0; cur != NULL; cur = next) {
		if (nlid == mlid) {
			(void)_lwp_unpark_all(lids, nlid, NULL);
			nlid = 0;
		}
		next = cur->next;
		pthread__assert(cur->lid != 0);
		lids[nlid++] = cur->lid;
		membar_exit();
		cur->lid = 0;
		/* No longer safe to touch 'cur' */
	}
	if (nlid == 1) {
		(void)_lwp_unpark(lids[0], NULL);
	} else if (nlid > 1) {
		(void)_lwp_unpark_all(lids, nlid, NULL);
	}
}

int
pthread_mutexattr_init(pthread_mutexattr_t *attr)
{
#if 0
	if (__predict_false(__uselibcstub))
		return __libc_mutexattr_init_stub(attr);
#endif

	attr->ptma_magic = _PT_MUTEXATTR_MAGIC;
	attr->ptma_private = (void *)PTHREAD_MUTEX_DEFAULT;
	return 0;
}

int
pthread_mutexattr_destroy(pthread_mutexattr_t *attr)
{
	if (__predict_false(__uselibcstub))
		return __libc_mutexattr_destroy_stub(attr);

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	attr->ptma_magic = _PT_MUTEXATTR_DEAD;

	return 0;
}

int
pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *typep)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	*typep = MUTEX_GET_TYPE(attr->ptma_private);
	return 0;
}

int
pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type)
{

	if (__predict_false(__uselibcstub))
		return __libc_mutexattr_settype_stub(attr, type);

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	switch (type) {
	case PTHREAD_MUTEX_NORMAL:
	case PTHREAD_MUTEX_ERRORCHECK:
	case PTHREAD_MUTEX_RECURSIVE:
		MUTEX_SET_TYPE(attr->ptma_private, type);
		return 0;
	default:
		return EINVAL;
	}
}

int
pthread_mutexattr_getprotocol(const pthread_mutexattr_t *attr, int*proto)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	*proto = MUTEX_GET_PROTOCOL(attr->ptma_private);
	return 0;
}

int
pthread_mutexattr_setprotocol(pthread_mutexattr_t* attr, int proto)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	switch (proto) {
	case PTHREAD_PRIO_NONE:
	case PTHREAD_PRIO_PROTECT:
		MUTEX_SET_PROTOCOL(attr->ptma_private, proto);
		return 0;
	case PTHREAD_PRIO_INHERIT:
		return ENOTSUP;
	default:
		return EINVAL;
	}
}

int
pthread_mutexattr_getprioceiling(const pthread_mutexattr_t *attr, int *ceil)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	*ceil = MUTEX_GET_CEILING(attr->ptma_private);
	return 0;
}

static bool
pthread__ceiling_ok(int ceil)
{
	int serrno = errno;
	int lo = sched_get_priority_min(SCHED_FIFO);
	int hi = sched_get_priority_max(SCHED_FIFO);

	errno = serrno;
	return lo != -1 && hi != -1 && ceil >= lo && ceil <= hi &&
	    ceil <= 0xff;
}

int
pthread_mutexattr_setprioceiling(pthread_mutexattr_t *attr, int ceil)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	if (!pthread__ceiling_ok(ceil))
		return EINVAL;

	MUTEX_SET_CEILING(attr->ptma_private, ceil);
	return 0;
}

int
pthread_mutexattr_getpshared(const pthread_mutexattr_t * __restrict attr,
    int * __restrict pshared)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	*pshared = ((uintptr_t)attr->ptma_private & MUTEXATTR_PSHARED) ?
	    PTHREAD_PROCESS_SHARED : PTHREAD_PROCESS_PRIVATE;
	return 0;
}

int
pthread_mutexattr_setpshared(pthread_mutexattr_t *attr, int pshared)
{
	uintptr_t val;

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	val = (uintptr_t)attr->ptma_private;
	switch (pshared) {
	case PTHREAD_PROCESS_PRIVATE:
		attr->ptma_private = (void *)(val & ~MUTEXATTR_PSHARED);
		return 0;
	case PTHREAD_PROCESS_SHARED:
		attr->ptma_private = (void *)(val | MUTEXATTR_PSHARED);
		return 0;
	}
	return EINVAL;
}

int
pthread_mutexattr_getrobust(const pthread_mutexattr_t * __restrict attr,
    int * __restrict robust)
{

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	*robust = ((uintptr_t)attr->ptma_private & MUTEXATTR_ROBUST) ?
	    PTHREAD_MUTEX_ROBUST : PTHREAD_MUTEX_STALLED;
	return 0;
}

int
pthread_mutexattr_setrobust(pthread_mutexattr_t *attr, int robust)
{
	uintptr_t val;

	pthread__error(EINVAL, "Invalid mutex attribute",
	    attr->ptma_magic == _PT_MUTEXATTR_MAGIC);

	val = (uintptr_t)attr->ptma_private;
	switch (robust) {
	case PTHREAD_MUTEX_STALLED:
		attr->ptma_private = (void *)(val & ~MUTEXATTR_ROBUST);
		return 0;
	case PTHREAD_MUTEX_ROBUST:
		attr->ptma_private = (void *)(val | MUTEXATTR_ROBUST);
		return 0;
	}
	return EINVAL;
}

/*
 * Futex-word mutexes: process-shared, robust, or both.
 */

__CTASSERT(sizeof(struct pthread__robust_head) == _FUTEX_ROBUST_HEAD_SIZE);
__CTASSERT(offsetof(struct pthread__robust_head, prh_pending) ==
    offsetof(struct futex_robust_list_head, pending_list));

static int
pthread__mutex_robust_register(pthread_t self)
{
	struct pthread__robust_head *h = &self->pt_robust;

	h->prh_list = h;
	h->prh_offset = (long)offsetof(pthread_mutex_t, ptm_futex) -
	    (long)offsetof(pthread_mutex_t, ptm_waiters);
	h->prh_pending = NULL;
	if (__futex_set_robust_list(h, sizeof(*h)) == -1)
		return errno;
	self->pt_robust_registered = true;
	return 0;
}

/*
 * The robust list links the mutexes' ptm_waiters fields: each entry's
 * address is that of its own next pointer, and the list ends at the
 * head.  A thread holds few robust mutexes, so unlinking walks it.
 */
static void
pthread__mutex_robust_link(pthread_t self, pthread_mutex_t *ptm)
{
	struct pthread__robust_head *h = &self->pt_robust;

	ptm->ptm_waiters = h->prh_list;
	__insn_barrier();
	h->prh_list = __UNVOLATILE(&ptm->ptm_waiters);
}

static void
pthread__mutex_robust_unlink(pthread_t self, pthread_mutex_t *ptm)
{
	struct pthread__robust_head *h = &self->pt_robust;
	void * volatile *pp;

	for (pp = &h->prh_list; *pp != (void *)h; pp = *pp) {
		if (*pp == (void *)&ptm->ptm_waiters) {
			*pp = ptm->ptm_waiters;
			return;
		}
	}
}

static int
pthread__mutex_futex_lock(pthread_mutex_t *ptm, uintptr_t flags,
    clockid_t clock, const struct timespec *ts, bool trylock)
{
	volatile unsigned int *word = MUTEX_WORD(ptm);
	pthread_t self = pthread__self();
	const unsigned int tid = (unsigned int)self->pt_lid;
	const bool robust = MUTEX_ROBUST(flags) != 0;
	unsigned int v, waiters;
	int error, serrno;

	pthread__assert(tid != 0 && (tid & ~FUTEX_TID_MASK) == 0);

	v = *word;
	if (v == MUTEX_NOTRECOVERABLE)
		return ENOTRECOVERABLE;
	if ((v & FUTEX_TID_MASK) == tid && (v & FUTEX_OWNER_DIED) == 0) {
		if (MUTEX_RECURSIVE(flags)) {
			if (MUTEX_RECURSED(ptm) == INT_MAX)
				return EAGAIN;
			ptm->ptm_recursed++;
			return 0;
		}
		if (trylock)
			return EBUSY;
		if (robust || __SIMPLELOCK_LOCKED_P(&ptm->ptm_errorcheck))
			return EDEADLK;
		/* A normal mutex locked twice deadlocks, as POSIX says. */
	}

	serrno = errno;
	if (robust && !self->pt_robust_registered) {
		error = pthread__mutex_robust_register(self);
		if (error != 0) {
			errno = serrno;
			return error;
		}
	}
	if (MUTEX_PROTECT(flags) && _sched_protect(ptm->ptm_ceiling) == -1) {
		error = errno;
		errno = serrno;
		return error;
	}

	if (robust) {
		self->pt_robust.prh_pending = __UNVOLATILE(&ptm->ptm_waiters);
		__insn_barrier();
	}

	/*
	 * Once this thread has slept, others may sleep too: keep
	 * FUTEX_WAITERS set when taking the lock, so that unlocking
	 * wakes them.
	 */
	waiters = 0;
	for (;;) {
		v = *word;
		if (v == MUTEX_NOTRECOVERABLE) {
			error = ENOTRECOVERABLE;
			break;
		}
		if ((v & FUTEX_TID_MASK) == 0 || (v & FUTEX_OWNER_DIED)) {
			if (atomic_cas_uint(word, v,
			    tid | (v & FUTEX_WAITERS) | waiters) != v)
				continue;
			error = (v & FUTEX_OWNER_DIED) ? EOWNERDEAD : 0;
			break;
		}
		if (trylock) {
			error = EBUSY;
			break;
		}
		if (pthread__mutex_bad_timeout(ts)) {
			error = EINVAL;
			break;
		}
		if ((v & FUTEX_WAITERS) == 0 &&
		    atomic_cas_uint(word, v, v | FUTEX_WAITERS) != v)
			continue;
		waiters = FUTEX_WAITERS;
		if (__futex((volatile int *)word, FUTEX_WAIT_BITSET |
		    (clock == CLOCK_REALTIME ? FUTEX_CLOCK_REALTIME : 0),
		    (int)(v | FUTEX_WAITERS), ts, NULL, 0,
		    FUTEX_BITSET_MATCH_ANY) == -1 && errno != EAGAIN &&
		    errno != EINTR) {
			error = errno;
			break;
		}
	}

	if (error == 0 || error == EOWNERDEAD) {
		membar_acquire();
		if (robust) {
			pthread__mutex_robust_link(self, ptm);
			if (error == EOWNERDEAD)
				ptm->ptm_recursed = MUTEX_INCONSISTENT;
		}
	} else if (MUTEX_PROTECT(flags)) {
		(void)_sched_protect(-1);
	}
	if (robust) {
		__insn_barrier();
		self->pt_robust.prh_pending = NULL;
	}
	errno = serrno;
	return error;
}

static int
pthread__mutex_futex_unlock(pthread_mutex_t *ptm, uintptr_t flags)
{
	volatile unsigned int *word = MUTEX_WORD(ptm);
	pthread_t self = pthread__self();
	unsigned int v, nv;
	int serrno;

	v = *word;
	if ((v & ~FUTEX_WAITERS) != (unsigned int)self->pt_lid)
		return EPERM;
	if (MUTEX_RECURSIVE(flags) && MUTEX_RECURSED(ptm) != 0) {
		ptm->ptm_recursed--;
		return 0;
	}

	serrno = errno;
	nv = 0;
	if (MUTEX_ROBUST(flags)) {
		if (ptm->ptm_recursed & MUTEX_INCONSISTENT)
			nv = MUTEX_NOTRECOVERABLE;
		ptm->ptm_recursed = 0;
		self->pt_robust.prh_pending = __UNVOLATILE(&ptm->ptm_waiters);
		__insn_barrier();
		pthread__mutex_robust_unlink(self, ptm);
	}

	membar_release();
	v = atomic_swap_uint(word, nv);
	if (nv == MUTEX_NOTRECOVERABLE)
		(void)__futex((volatile int *)word, FUTEX_WAKE, INT_MAX,
		    NULL, NULL, 0, 0);
	else if (v & FUTEX_WAITERS)
		(void)__futex((volatile int *)word, FUTEX_WAKE, 1,
		    NULL, NULL, 0, 0);

	if (MUTEX_ROBUST(flags)) {
		__insn_barrier();
		self->pt_robust.prh_pending = NULL;
	}
	if (MUTEX_PROTECT(flags))
		(void)_sched_protect(-1);
	errno = serrno;
	return 0;
}

int
pthread_mutex_consistent(pthread_mutex_t *ptm)
{

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

	if (!MUTEX_ROBUST(ptm->ptm_owner) ||
	    !_pthread_mutex_held_np(ptm) ||
	    (ptm->ptm_recursed & MUTEX_INCONSISTENT) == 0)
		return EINVAL;
	ptm->ptm_recursed &= ~MUTEX_INCONSISTENT;
	return 0;
}

/*
 * In order to avoid unnecessary contention on interlocking mutexes, we try
 * to defer waking up threads until we unlock the mutex.  The threads will
 * be woken up when the calling thread (self) releases the mutex.
 */
void
pthread__mutex_deferwake(pthread_t self, pthread_mutex_t *ptm,
    struct pthread__waiter *head)
{
	struct pthread__waiter *tail, *n, *o;

	pthread__assert(head != NULL);

	if (__predict_false(ptm == NULL ||
	    MUTEX_OWNER(ptm->ptm_owner) != (uintptr_t)self)) {
	    	pthread__mutex_wakeup(self, head);
	    	return;
	}

	/* This is easy if no existing waiters on mutex. */
	if (atomic_cas_ptr(&ptm->ptm_waiters, NULL, head) == NULL) {
		return;
	}

	/* Oops need to append.  Find the tail of the new queue. */
	for (tail = head; tail->next != NULL; tail = tail->next) {
		/* nothing */
	}

	/* Append atomically. */
	for (o = ptm->ptm_waiters;; o = n) {
		tail->next = o;
#ifndef PTHREAD__ATOMIC_IS_MEMBAR
		membar_producer();
#endif
		n = atomic_cas_ptr(&ptm->ptm_waiters, o, head);
		if (__predict_true(n == o)) {
			break;
		}
	}
}

int
pthread_mutex_getprioceiling(const pthread_mutex_t *ptm, int *ceil)
{

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

	if (!MUTEX_PROTECT(ptm->ptm_owner))
		return EINVAL;
	*ceil = ptm->ptm_ceiling;
	return 0;
}

int
pthread_mutex_setprioceiling(pthread_mutex_t *ptm, int ceil, int *old_ceil)
{
	int error;

	pthread__error(EINVAL, "Invalid mutex",
	    ptm->ptm_magic == _PT_MUTEX_MAGIC);

	if (!MUTEX_PROTECT(ptm->ptm_owner) || !pthread__ceiling_ok(ceil))
		return EINVAL;
	error = pthread_mutex_lock(ptm);
	if (error == 0) {
		*old_ceil = ptm->ptm_ceiling;
		ptm->ptm_ceiling = (unsigned char)ceil;
		pthread_mutex_unlock(ptm);
	}
	return error;
}

int
_pthread_mutex_held_np(pthread_mutex_t *ptm)
{

	if (MUTEX_FUTEX(ptm->ptm_owner))
		return (*MUTEX_WORD(ptm) & ~FUTEX_WAITERS) ==
		    (unsigned int)pthread__self()->pt_lid;
	return MUTEX_OWNER(ptm->ptm_owner) == (uintptr_t)pthread__self();
}

pthread_t
_pthread_mutex_owner_np(pthread_mutex_t *ptm)
{

	/* The owner of a shared mutex may be in another process. */
	if (MUTEX_FUTEX(ptm->ptm_owner))
		return _pthread_mutex_held_np(ptm) ? pthread__self() : NULL;
	return (pthread_t)MUTEX_OWNER(ptm->ptm_owner);
}
