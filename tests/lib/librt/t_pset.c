/*	$NetBSD$	*/

/*
 * Copyright (c) 2026 The aiBSD contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/cdefs.h>
__RCSID("$NetBSD$");

#include <sys/param.h>
#include <sys/pset.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/wait.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <atf-c.h>

ATF_TC(pset_take_cpu);
ATF_TC_HEAD(pset_take_cpu, tc)
{

	atf_tc_set_md_var(tc, "descr", "A processor set gets its only CPU, "
	    "and loses it, with a process bound to the set");
	atf_tc_set_md_var(tc, "require.user", "root");
}
ATF_TC_BODY(pset_take_cpu, tc)
{
	psetid_t psid;
	pid_t pid, waited;
	size_t len;
	int fd[2], i, ncpu, status, taken = 0;
	char byte;
	bool ready = false;

	len = sizeof(ncpu);
	ATF_REQUIRE(sysctlbyname("hw.ncpu", &ncpu, &len, NULL, 0) == 0);
	if (ncpu < 2)
		atf_tc_skip("needs two CPUs");
	ATF_REQUIRE(socketpair(AF_LOCAL, SOCK_STREAM, 0, fd) == 0);
	ATF_REQUIRE_MSG(pset_create(&psid) == 0, "pset_create: %s",
	    strerror(errno));

	pid = fork();
	if (pid == -1) {
		ATF_CHECK_MSG(false, "fork: %s", strerror(errno));
		goto destroy;
	}
	if (pid == 0) {
		(void)close(fd[0]);
		if (pset_bind(psid, P_PID, P_MYID, NULL) != 0)
			_exit(1);
		do {
			if (write(fd[1], "r", 1) != 1)
				_exit(1);
		} while (read(fd[1], &byte, 1) == 1);
		_exit(0);
	}

	(void)close(fd[1]);
	if (read(fd[0], &byte, 1) != 1) {
		ATF_CHECK_MSG(false, "child did not bind to processor set");
		goto reap;
	}
	ready = true;
	for (i = 0; i < ncpu; i++) {
		/* Skip CPUs that are offline or reserved by an affinity mask. */
		if (pset_assign(psid, i, NULL) != 0)
			continue;
		taken++;
		/* The child must run in this set before it loses its CPU. */
		ATF_CHECK(send(fd[0], "x", 1, MSG_NOSIGNAL) == 1 &&
		    read(fd[0], &byte, 1) == 1);
		ATF_CHECK_MSG(pset_assign(PS_NONE, i, NULL) == 0,
		    "CPU %d: %s", i, strerror(errno));
	}
	ATF_CHECK_MSG(pset_bind(PS_NONE, P_PID, pid, NULL) == 0,
	    "release child from processor set: %s", strerror(errno));
reap:
	(void)close(fd[0]);
	do {
		waited = waitpid(pid, &status, 0);
	} while (waited == -1 && errno == EINTR);
	ATF_CHECK_MSG(waited == pid, "waitpid: %s", strerror(errno));
	if (waited == pid)
		ATF_CHECK_MSG(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		    "child status %d", status);
destroy:
	ATF_CHECK_MSG(pset_destroy(psid) == 0, "pset_destroy: %s",
	    strerror(errno));
	if (taken == 0 && ready)
		atf_tc_skip("no CPU could be assigned");
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, pset_take_cpu);

	return atf_no_error();
}
