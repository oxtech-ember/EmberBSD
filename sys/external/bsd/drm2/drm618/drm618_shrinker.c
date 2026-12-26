/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: dist618/drm/i915/gem/i915_gem_shrinker.c (how the
 * driver allocates, fills in, registers and frees its shrinker) and the layer header
 * linux/shrinker.h; the GPL original was not read.
 *
 * The caller owns an allocated shrinker until shrinker_free returns.
 * UVM keeps the sole registry for both DRM versions.
 */
#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/kmem.h>
#include <sys/stdarg.h>
#include <sys/systm.h>

#include <linux/shrinker.h>

struct shrinker *
shrinker_alloc(unsigned int flags, const char *fmt, ...)
{
	struct shrinker *s = kmem_zalloc(sizeof(*s), KM_SLEEP);
	va_list ap;

	s->flags = flags;
	s->seeks = DEFAULT_SEEKS;
	va_start(ap, fmt);
	vsnprintf(s->name, sizeof(s->name), fmt, ap);
	va_end(ap);
	return s;
}

void
shrinker_register(struct shrinker *s)
{

	KASSERT(s->count_objects != NULL && s->scan_objects != NULL);
	(void)register_shrinker(s);
}

void
shrinker_free(struct shrinker *s)
{

	if (s == NULL)
		return;
	unregister_shrinker(s);
	kmem_free(s, sizeof(*s));
}
