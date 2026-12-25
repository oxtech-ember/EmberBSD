/* $NetBSD$ */

/*-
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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/atomic.h>
#include <sys/cpu.h>
#include <sys/kcpuset.h>
#include <sys/kthread.h>
#include <sys/lwp.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/sched.h>
#include <sys/sysctl.h>

MODULE(MODULE_CLASS_MISC, affinity_tester, NULL);

struct test_state {
	const char *error;
	bool done;
};

struct changer_state {
	lwp_t *target;
	struct test_state *test;
};

static char result[160];
static struct sysctllog *clog;
static kmutex_t run_lock;

static struct cpu_info *
other_cpu(void)
{
	struct cpu_info *ci, *here = curcpu();
	CPU_INFO_ITERATOR cii;

	for (CPU_INFO_FOREACH(cii, ci)) {
		if (ci != here &&
		    (ci->ci_schedstate.spc_flags & SPCF_OFFLINE) == 0 &&
		    ci->ci_schedstate.spc_psid == here->ci_schedstate.spc_psid)
			return ci;
	}
	return NULL;
}

static void
mover_thread(void *arg)
{
	struct test_state *test = arg;
	kcpuset_t *mask, *old;
	struct cpu_info *ci;
	unsigned int i;

	for (i = 0; i < 100; i++) {
		ci = other_cpu();
		if (ci == NULL) {
			test->error = "no other online CPU in this processor set";
			break;
		}
		/*
		 * A migration request alone lets an idle CPU steal the
		 * thread back.  Restrict this private thread to the chosen
		 * CPU, as in _sched_setaffinity.  The LWP takes the new
		 * reference and drops its final mask at exit.
		 */
		kcpuset_create(&mask, true);
		kcpuset_set(mask, cpu_index(ci));
		lwp_lock(curlwp);
		old = curlwp->l_affinity;
		curlwp->l_affinity = mask;
		lwp_migrate(curlwp, ci);
		if (old != NULL)
			kcpuset_unuse(old, NULL);
		yield();
		if (curcpu() != ci) {
			test->error = "priority change interrupted migration";
			break;
		}
	}
	atomic_store_release(&test->done, true);
	kthread_exit(0);
}

static void
changer_thread(void *arg)
{
	struct changer_state *changer = arg;
	pri_t pri;
	unsigned int i;

	lwp_lock(changer->target);
	pri = changer->target->l_priority;
	lwp_unlock(changer->target);
	for (i = 0; !atomic_load_acquire(&changer->test->done); i++) {
		lwp_lock(changer->target);
		lwp_changepri(changer->target, pri + (i & 1));
		lwp_unlock(changer->target);
		if (i % 1024 == 0)
			yield();
	}
	kthread_exit(0);
}

static const char *
test_changepri(void)
{
	struct test_state test = { .error = NULL, .done = false };
	struct changer_state changer = { .test = &test };
	lwp_t *mover, *worker;
	int error;

	/* The changer holds no sysctl lock while it yields to the mover. */
	error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN,
	    NULL, mover_thread, &test, &mover, "affmover");
	if (error != 0)
		return "cannot create migration thread";
	changer.target = mover;
	error = kthread_create(PRI_NONE, KTHREAD_MPSAFE | KTHREAD_MUSTJOIN,
	    NULL, changer_thread, &changer, &worker, "affchange");
	if (error != 0) {
		kthread_join(mover);
		return "cannot create priority thread";
	}
	kthread_join(worker);
	kthread_join(mover);
	return test.error;
}

static int
affinity_tester_run(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	char runname[32];
	const char *error;
	int rv;

	runname[0] = '\0';
	node = *rnode;
	node.sysctl_data = runname;
	node.sysctl_size = sizeof(runname);
	rv = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (rv != 0 || newp == NULL)
		return rv;

	mutex_enter(&run_lock);
	error = strcmp(runname, "changepri") == 0 ? test_changepri() :
	    "no such test";
	strlcpy(result, error != NULL ? error : "passed", sizeof(result));
	mutex_exit(&run_lock);
	return error != NULL ? EIO : 0;
}

static int
affinity_tester_init(void)
{
	const struct sysctlnode *rnode;
	int error;

	mutex_init(&run_lock, MUTEX_DEFAULT, IPL_NONE);
	strlcpy(result, "not run", sizeof(result));
	error = sysctl_createv(&clog, 0, NULL, &rnode, CTLFLAG_PERMANENT,
	    CTLTYPE_NODE, "affinity_tester", NULL, NULL, 0, NULL, 0,
	    CTL_KERN, CTL_CREATE, CTL_EOL);
	if (error != 0)
		goto fail;
	error = sysctl_createv(&clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_STRING, "run", NULL,
	    affinity_tester_run, 0, NULL, 32, CTL_CREATE, CTL_EOL);
	if (error != 0)
		goto fail;
	error = sysctl_createv(&clog, 0, &rnode, NULL, CTLFLAG_PERMANENT,
	    CTLTYPE_STRING, "result", NULL, NULL, 0, result, sizeof(result),
	    CTL_CREATE, CTL_EOL);
	if (error == 0)
		return 0;
fail:
	sysctl_teardown(&clog);
	mutex_destroy(&run_lock);
	return error;
}

static int
affinity_tester_modcmd(modcmd_t cmd, void *arg)
{
	switch (cmd) {
	case MODULE_CMD_INIT:
		return affinity_tester_init();
	case MODULE_CMD_FINI:
		sysctl_teardown(&clog);
		mutex_destroy(&run_lock);
		return 0;
	default:
		return ENOTTY;
	}
}
