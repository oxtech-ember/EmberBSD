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

/*
 * Kernel side of t_reclaim: a subsystem that caches pages registers a
 * UVM reclaim hook; when free memory runs short, the page daemon must
 * call it, and memory must come back.
 *
 * Writing 1 to kern.reclaim_test.run hoards pages until free memory is
 * below the page daemon's minimum, wakes the page daemon, and waits (up
 * to 10 s) for the hook to have been called and free memory to be back
 * above the target; then frees the rest.  kern.reclaim_test.result says
 * "ok" or what went wrong.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/types.h>
#include <sys/atomic.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#include <uvm/uvm.h>
#include <uvm/uvm_reclaim.h>

static char result[256];
static kmutex_t hoard_lock;
static struct pglist hoard;
static size_t nhoard;
static volatile unsigned hook_calls;
static volatile size_t hook_freed;

static size_t
hoard_count(void *arg)
{

	return atomic_load_relaxed(&nhoard);
}

static size_t
hoard_free(size_t n)
{
	struct vm_page *pg;
	size_t freed = 0;

	mutex_enter(&hoard_lock);
	while (freed < n && (pg = TAILQ_FIRST(&hoard)) != NULL) {
		TAILQ_REMOVE(&hoard, pg, pageq.queue);
		nhoard--;
		mutex_exit(&hoard_lock);
		uvm_pagefree(pg);
		freed++;
		mutex_enter(&hoard_lock);
	}
	mutex_exit(&hoard_lock);
	return freed;
}

/* The hook: called by the page daemon (through uvm_reclaim_run).  */
static size_t
hoard_reclaim(void *arg, size_t n)
{
	size_t freed;

	atomic_inc_uint(&hook_calls);
	freed = hoard_free(n);
	hook_freed += freed;
	return freed;
}

static struct uvm_reclaim_hook hook = {
	.urh_count = hoard_count,
	.urh_reclaim = hoard_reclaim,
	.urh_name = "reclaim_tester",
};

static void
hoard_free_all(void)
{

	(void)hoard_free(SIZE_MAX);
}

static void
test_pressure(void)
{
	struct vm_page *pg;
	int i;

	hook_calls = 0;
	hook_freed = 0;
	uvm_reclaim_hook_add(&hook);

	/*
	 * Hoard until below the page daemon's minimum.  Ordinary
	 * allocations stop at the kernel's reserve, which can be above
	 * it; dig into the reserve, but stop at half the minimum.
	 */
	while (atomic_load_relaxed(&hook_calls) == 0 &&
	    uvm_availmem(false) > uvmexp.freemin / 2) {
		pg = uvm_pagealloc(NULL, 0, NULL, 0);
		if (pg == NULL)
			pg = uvm_pagealloc(NULL, 0, NULL, UVM_PGA_USERESERVE);
		if (pg == NULL)
			break;
		mutex_enter(&hoard_lock);
		TAILQ_INSERT_TAIL(&hoard, pg, pageq.queue);
		nhoard++;
		mutex_exit(&hoard_lock);
	}
	uvm_kick_pdaemon();

	/* The page daemon calls us, and memory comes back.  */
	for (i = 0; i < 10 * hz && (atomic_load_relaxed(&hook_calls) == 0 ||
		 uvm_availmem(false) < uvmexp.freetarg); i++)
		kpause("reclaimt", false, 1, NULL);

	uvm_reclaim_hook_remove(&hook);
	if (hook_calls == 0 || hook_freed == 0)
		snprintf(result, sizeof(result),
		    "no pages returned (hoarded %zu, free %d, freemin %d)",
		    nhoard + hook_freed, uvm_availmem(false), uvmexp.freemin);
	else if (uvm_availmem(false) < uvmexp.freetarg)
		snprintf(result, sizeof(result),
		    "free %d below target %d after %u calls freeing %zu",
		    uvm_availmem(false), uvmexp.freetarg, hook_calls,
		    hook_freed);
	else
		snprintf(result, sizeof(result), "ok");

	hoard_free_all();
	printf("reclaim_tester: %u hook calls freed %zu pages\n",
	    hook_calls, hook_freed);
}

static kmutex_t run_lock;

static int
sysctl_run(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int n = 0, error;

	node.sysctl_data = &n;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (n != 1)
		return EINVAL;
	mutex_enter(&run_lock);
	test_pressure();
	mutex_exit(&run_lock);
	return 0;
}

static struct sysctllog *clog;

MODULE(MODULE_CLASS_MISC, reclaim_tester, NULL);

static int
reclaim_tester_modcmd(modcmd_t cmd, void *arg __unused)
{
	const struct sysctlnode *rnode;
	int error;

	switch (cmd) {
	case MODULE_CMD_INIT:
		mutex_init(&run_lock, MUTEX_DEFAULT, IPL_NONE);
		mutex_init(&hoard_lock, MUTEX_DEFAULT, IPL_NONE);
		TAILQ_INIT(&hoard);
		strlcpy(result, "not run", sizeof(result));
		error = sysctl_createv(&clog, 0, NULL, &rnode,
		    CTLFLAG_PERMANENT, CTLTYPE_NODE, "reclaim_test",
		    SYSCTL_DESCR("UVM reclaim hook test"),
		    NULL, 0, NULL, 0, CTL_KERN, CTL_CREATE, CTL_EOL);
		if (error == 0)
			error = sysctl_createv(&clog, 0, &rnode, NULL,
			    CTLFLAG_PERMANENT | CTLFLAG_READWRITE,
			    CTLTYPE_INT, "run", SYSCTL_DESCR("Run the test"),
			    sysctl_run, 0, NULL, 0, CTL_CREATE, CTL_EOL);
		if (error == 0)
			error = sysctl_createv(&clog, 0, &rnode, NULL,
			    CTLFLAG_PERMANENT, CTLTYPE_STRING, "result",
			    SYSCTL_DESCR("Outcome"),
			    NULL, 0, result, sizeof(result), CTL_CREATE,
			    CTL_EOL);
		if (error) {
			sysctl_teardown(&clog);
			mutex_destroy(&hoard_lock);
			mutex_destroy(&run_lock);
		}
		return error;
	case MODULE_CMD_FINI:
		sysctl_teardown(&clog);
		mutex_destroy(&hoard_lock);
		mutex_destroy(&run_lock);
		return 0;
	default:
		return ENOTTY;
	}
}
