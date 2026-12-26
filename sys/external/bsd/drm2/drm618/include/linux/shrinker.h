/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: dist618/drm/i915/gem/i915_gem_shrinker.c (the fields of
 * the shrinker it fills in: count_objects, scan_objects, seeks, batch, private_data; the calls
 * shrinker_alloc, shrinker_register, shrinker_free); the GPL original was not read.
 *
 * The shared LinuxKPI header owns the callbacks and the UVM hook.
 * This layer adds the allocated shrinker interface used by DRM 6.18.
 */
#ifndef _DRM618_LINUX_SHRINKER_H_
#define _DRM618_LINUX_SHRINKER_H_

#include_next <linux/shrinker.h>

struct shrinker *shrinker_alloc(unsigned int, const char *, ...);
void	shrinker_register(struct shrinker *);
void	shrinker_free(struct shrinker *);

#endif
