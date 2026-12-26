/*	$NetBSD: shrinker.h,v 1.6 2026/05/03 16:02:35 thorpej Exp $	*/

/*-
 * Copyright (c) 2013 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Taylor R. Campbell.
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

#ifndef _LINUX_SHRINKER_H_
#define _LINUX_SHRINKER_H_

#include <sys/errno.h>
#include <uvm/uvm.h>
#include <uvm/uvm_reclaim.h>

struct shrink_control {
	unsigned long	nr_to_scan;
	unsigned long	nr_scanned;
};

struct shrinker {
	int		(*shrink)(struct shrinker *, struct shrink_control *);
	unsigned long	(*count_objects)(struct shrinker *,
			    struct shrink_control *);
	unsigned long	(*scan_objects)(struct shrinker *,
			    struct shrink_control *);
	int		seeks;
	size_t		batch;
	void		*private_data;
	unsigned int	flags;
	char		name[40];
	bool		registered;
	struct uvm_reclaim_hook hook;
};

#define	SHRINK_STOP	(~0UL)

#define	DEFAULT_SEEKS	2	/* XXX cargo-culted from Linux */

/*
 * Both DRM versions report counts and scan results in pages. The UVM
 * owner bounds a pass and waits for a scan before it removes a hook.
 * A callback must not wait for memory or change the hook list.
 */
#define	SHRINK_EMPTY	(~0UL - 1)

static inline size_t
linux_shrinker_count(void *arg)
{
	struct shrinker *s = arg;
	struct shrink_control sc = { 0 };
	const unsigned long n = (*s->count_objects)(s, &sc);

	return n == SHRINK_EMPTY || n == SHRINK_STOP ? 0 : n;
}

static inline size_t
linux_shrinker_scan(void *arg, size_t pages)
{
	struct shrinker *s = arg;
	struct shrink_control sc = {
		.nr_to_scan = pages,
		.nr_scanned = pages,
	};
	const unsigned long n = (*s->scan_objects)(s, &sc);

	return n == SHRINK_STOP || n == SHRINK_EMPTY ? 0 : n;
}

static inline int
register_shrinker(struct shrinker *s)
{

	if (s->registered)
		return 0;
	if (s->count_objects == NULL || s->scan_objects == NULL)
		return -EINVAL;
	s->hook.urh_count = linux_shrinker_count;
	s->hook.urh_reclaim = linux_shrinker_scan;
	s->hook.urh_arg = s;
	s->hook.urh_name = s->name[0] ? s->name : "drm";
	uvm_reclaim_hook_add(&s->hook);
	s->registered = true;
	return 0;
}

static inline void
unregister_shrinker(struct shrinker *s)
{

	if (s->registered) {
		uvm_reclaim_hook_remove(&s->hook);
		s->registered = false;
	}
}

static inline bool
current_is_kswapd(void)
{
	return uvm_lwp_is_pagedaemon(curlwp);
}

static inline size_t
get_nr_swap_pages(void)
{
	return uvmexp.swpages;
}

#endif  /* _LINUX_SHRINKER_H_ */
