/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the uses of the names in dist618/drm/i915; the GPL
 * original was not read.
 *
 * Set up and tear down what drm618_deferred.c needs: the queues of variables, the softints
 * of tasklets and irq_work.  Called by the module of the core (drm618_module.c).
 */
#ifndef _DRM618_DEFERRED_H_
#define _DRM618_DEFERRED_H_

/* 0 or a negative Linux errno */
int	drm618_deferred_init(void);
/* EBUSY while a tasklet that is disabled waits in the queue (it could not run before the module goes), else 0 */
int	drm618_deferred_busy(void);
/* waits for the tasklets and works that are queued, then tears down */
void	drm618_deferred_fini(void);

struct rcu_head;
extern volatile unsigned drm618_kfree_rcu_pending;
void	drm618_kfree_rcu_nonode(struct rcu_head *, void *);
void	drm618_kfree_rcu_wait(void);

#endif
