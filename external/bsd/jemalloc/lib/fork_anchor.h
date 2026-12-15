/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Forced into jemalloc.c (where malloc and free live) by Makefile.inc.
 *
 * fork() refers to the allocator's fork hooks weakly, so that a static
 * program with its own malloc and free does not pull jemalloc in through
 * fork().  A weak reference does not pull an archive member, though:
 * whenever jemalloc's malloc is linked, this table makes it pull its own
 * fork hooks along, so fork() still locks the allocator.
 */
void	_malloc_prefork(void);
void	_malloc_postfork(void);
void	_malloc_postfork_child(void);

static void (*const __je_fork_hooks[])(void) __attribute__((__used__)) = {
	_malloc_prefork,
	_malloc_postfork,
	_malloc_postfork_child,
};
