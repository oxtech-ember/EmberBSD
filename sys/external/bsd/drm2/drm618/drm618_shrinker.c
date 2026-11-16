/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: dist618/drm/i915/gem/i915_gem_shrinker.c (how the
 * driver allocates, fills in, registers and frees its shrinker) and the layer header
 * linux/shrinker.h; the GPL original was not read.
 *
 * Shrinkers as a record: the driver allocates one, fills in count_objects and
 * scan_objects and registers it; the layer keeps the list.  The demand of the kernel
 * for memory does not reach it (no hook of the page daemon is used): the scan
 * runs only when a caller asks for it with drm618_shrink_all.  The console says so
 * once, at the first registration.
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/kmem.h>
#include <sys/mutex.h>
#include <sys/queue.h>
#include <sys/stdarg.h>
#include <sys/systm.h>

#include <drm618_statics.h>
#include <linux/mutex.h>
#include <linux/shrinker.h>

DEFINE_MUTEX(drm618_shrinker_lock);
static TAILQ_HEAD(, shrinker) shrinkers = TAILQ_HEAD_INITIALIZER(shrinkers);

struct shrinker *
shrinker_alloc(unsigned int flags, const char *fmt, ...)
{
	struct shrinker *s = kmem_zalloc(sizeof(*s), KM_SLEEP);
	va_list ap;

	s->flags = flags;
	va_start(ap, fmt);
	vsnprintf(s->name, sizeof(s->name), fmt, ap);
	va_end(ap);
	return s;
}

void
shrinker_register(struct shrinker *s)
{
	static volatile unsigned said;

	if (atomic_swap_uint(&said, 1) == 0)
		printf("drm618: the demand of the kernel for memory is not delivered to shrinkers"
		    " (first: %s); they run when the driver asks (drm618_shrink_all)\n", s->name);
	mutex_lock(&drm618_shrinker_lock);
	if (!s->registered) {
		TAILQ_INSERT_TAIL(&shrinkers, s, link);
		s->registered = true;
	}
	mutex_unlock(&drm618_shrinker_lock);
}

void
shrinker_free(struct shrinker *s)
{

	if (s == NULL)
		return;
	mutex_lock(&drm618_shrinker_lock);
	if (s->registered) {
		TAILQ_REMOVE(&shrinkers, s, link);
		s->registered = false;
	}
	mutex_unlock(&drm618_shrinker_lock);
	kmem_free(s, sizeof(*s));
}

/*
 * Ask every registered shrinker for up to nr_to_scan objects: count, then scan what
 * was counted (at most nr_to_scan).  Returns what the scans freed.  The callbacks run
 * with the list locked: they must not register or free a shrinker.
 */
unsigned long
drm618_shrink_all(unsigned long nr_to_scan)
{
	struct shrinker *s;
	unsigned long freed = 0;

	mutex_lock(&drm618_shrinker_lock);
	TAILQ_FOREACH(s, &shrinkers, link) {
		struct shrink_control sc = { .nr_to_scan = 0, .nr_scanned = 0 };
		unsigned long count, got;

		if (s->count_objects == NULL || s->scan_objects == NULL)
			continue;
		count = (*s->count_objects)(s, &sc);
		if (count == 0 || count == SHRINK_STOP)
			continue;
		sc.nr_to_scan = MIN(count, nr_to_scan);
		sc.nr_scanned = 0;
		got = (*s->scan_objects)(s, &sc);
		if (got != SHRINK_STOP)
			freed += got;
	}
	mutex_unlock(&drm618_shrinker_lock);
	return freed;
}
