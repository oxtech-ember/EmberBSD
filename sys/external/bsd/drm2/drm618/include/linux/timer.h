/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of timer_pending, timer_active and
 * timer_expired in dist618/drm/i915 (a pointer to a const object; a member that
 * reads "armed and not cancelled", see i915_timer_util.h); the GPL original was not
 * read.
 *
 * Shadow of the shared <linux/timer.h> for the 6.18 sources.  The shared timer is a
 * callout and the 5.6 drivers use it as it is; here it is renamed and wrapped in a
 * structure with the member expires, which i915 reads as "armed and not cancelled":
 * mod_timer sets it (to the expiry, 1 for an expiry of 0), the firing of the timer
 * and del_timer leave it as it is (an expired timer is one that is armed and no
 * longer pending), drm618_timer_clear_expires and timer_setup zero it.  The callout
 * is the first member: the timer passed to the callback is the structure.  The
 * structures of the two cores differ: all modules of the 6.18 core are built
 * together (drm618/README).
 */
#ifndef _DRM618_LINUX_TIMER_H_
#define _DRM618_LINUX_TIMER_H_

#include <sys/atomic.h>

#define	timer_list		drm618_shared_timer_list
#define	timer_pending		drm618_shared_timer_pending
#define	timer_setup		drm618_shared_timer_setup
#define	mod_timer		drm618_shared_mod_timer
#define	mod_timer_pinned	drm618_shared_mod_timer_pinned
#define	del_timer		drm618_shared_del_timer
#define	del_timer_sync		drm618_shared_del_timer_sync
#include_next <linux/timer.h>
#undef	timer_list
#undef	timer_pending
#undef	timer_setup
#undef	mod_timer
#undef	mod_timer_pinned
#undef	del_timer
#undef	del_timer_sync

struct timer_list {
	struct drm618_shared_timer_list	tl_shared;
	unsigned long			expires;
};

static inline void
timer_setup(struct timer_list *timer, void (*fn)(struct timer_list *), int flags)
{

	atomic_store_relaxed(&timer->expires, 0);
	drm618_shared_timer_setup(&timer->tl_shared,
	    (void (*)(struct drm618_shared_timer_list *))(void *)fn, flags);
}

static inline int
mod_timer(struct timer_list *timer, unsigned long then)
{

	/* before the timer is armed: a timer that fires at once is already marked */
	atomic_store_relaxed(&timer->expires, then != 0 ? then : 1);
	return drm618_shared_mod_timer(&timer->tl_shared, then);
}

static inline void
mod_timer_pinned(struct timer_list *timer, unsigned long then)
{

	atomic_store_relaxed(&timer->expires, then != 0 ? then : 1);
	drm618_shared_mod_timer_pinned(&timer->tl_shared, then);
}

static inline int
del_timer(struct timer_list *timer)
{

	return drm618_shared_del_timer(&timer->tl_shared);
}

static inline int
del_timer_sync(struct timer_list *timer)
{

	return drm618_shared_del_timer_sync(&timer->tl_shared);
}

static inline bool
timer_pending(const struct timer_list *timer)
{

	return drm618_shared_timer_pending(__UNCONST(&timer->tl_shared));
}

#endif
