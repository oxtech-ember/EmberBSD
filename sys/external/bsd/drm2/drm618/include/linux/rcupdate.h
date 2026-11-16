/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Origin: EmberBSD.  Shadow of the shared <linux/rcupdate.h> for the 6.18 sources: kfree_rcu goes
 * through drm618_kfree_rcu (drm618_deferred.c), which frees with the kfree of this layer after
 * the grace period, so that the records of the locks in the object are dropped when the memory
 * really goes and not before (a reader may still use the lock until then).
 */
#ifndef _DRM618_LINUX_RCUPDATE_H_
#define _DRM618_LINUX_RCUPDATE_H_

#include_next <linux/rcupdate.h>

#undef	kfree_rcu
void	drm618_kfree_rcu(struct rcu_head *, void *);
#define	kfree_rcu(P, F)	drm618_kfree_rcu(&(P)->F, (P))

#endif
