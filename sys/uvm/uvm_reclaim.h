/*	$NetBSD$	*/

/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 The aiBSD contributors.
 * All rights reserved.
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHORS AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHORS OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#ifndef _UVM_UVM_RECLAIM_H_
#define _UVM_UVM_RECLAIM_H_

/*
 * Reclaim hooks: subsystems that cache pages of their own -- graphics
 * drivers' page pools and buffer caches, for example -- register a hook,
 * and when free memory runs short the page daemon's pool drain thread
 * asks them to give pages back, in proportion to what each reports it
 * could free.  Hooks run in thread context.  Callbacks may sleep, but
 * must not wait for memory or add or remove hooks.  See uvm_reclaim.c.
 */

#include <sys/types.h>
#include <sys/queue.h>

struct uvm_reclaim_hook {
	/* Return the pages the subsystem could free now (an estimate). */
	size_t		(*urh_count)(void *);
	/* Free up to n pages and return how many were freed. */
	size_t		(*urh_reclaim)(void *, size_t);
	void		*urh_arg;
	const char	*urh_name;

	/* Private to a scan. */
	size_t		urh_pages;
	TAILQ_ENTRY(uvm_reclaim_hook)	urh_entry;
};

#ifdef _KERNEL
void	uvm_reclaim_hook_add(struct uvm_reclaim_hook *);
/* Remove waits until any running callback for the hook has returned. */
void	uvm_reclaim_hook_remove(struct uvm_reclaim_hook *);
/* Ask hooks to reclaim up to target pages and return pages freed. */
size_t	uvm_reclaim_run(size_t);
/* Wait until callbacks already running have returned. */
void	uvm_reclaim_barrier(void);
#endif

#endif	/* _UVM_UVM_RECLAIM_H_ */
