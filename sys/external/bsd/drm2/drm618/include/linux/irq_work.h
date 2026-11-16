/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the use of irq_work_queue and irq_work_sync in
 * dist618/drm/i915/gt/intel_breadcrumbs.c and i915_sw_fence.c; the GPL original was not read.
 *
 * Shadow of the shared <linux/irq_work.h> for the 6.18 sources.  The structure and
 * init_irq_work are the shared ones.  The shared queue clears its pending flag before the
 * callback runs, has no running state, and its callbacks may free the work (the shared
 * fence array does), so a wait for a callback to return cannot be added to it.  The 6.18
 * sources queue through drm618_irq_work_queue (drm618_deferred.c), which keeps a running
 * state in the same flag word, as Linux does: the callback must not free the work, it
 * has to be waited for with irq_work_sync.  A work is queued by the one queue or the other,
 * never by both.
 */
#ifndef _DRM618_LINUX_IRQ_WORK_H_
#define _DRM618_LINUX_IRQ_WORK_H_

#include_next <linux/irq_work.h>

#undef	irq_work_queue
#define	irq_work_queue	drm618_irq_work_queue

bool	drm618_irq_work_queue(struct irq_work *);
/* wait until a queued or running callback has returned (process context) */
void	irq_work_sync(struct irq_work *);

#endif
