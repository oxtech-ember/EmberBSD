/* $NetBSD: t_wait.c,v 1.10 2021/07/17 14:03:35 martin Exp $ */

/*-
 * Copyright (c) 2016 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Christos Zoulas.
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
#include <sys/cdefs.h>
__RCSID("$NetBSD: t_wait.c,v 1.10 2021/07/17 14:03:35 martin Exp $");

#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/ptrace.h>

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atf-c.h>

ATF_TC(wait6_invalid);
ATF_TC_HEAD(wait6_invalid, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Test that wait6(2) returns EINVAL with 0 options");
}

ATF_TC_BODY(wait6_invalid, tc)
{
	siginfo_t si;
	struct wrusage wru;
	int st;
	ATF_REQUIRE(wait6(P_ALL, 0, &st, 0, &wru, &si) == -1
	    && errno == EINVAL);
}

ATF_TC(wait6_exited);
ATF_TC_HEAD(wait6_exited, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Test that wait6(2) handled exiting process and code");
}

ATF_TC_BODY(wait6_exited, tc)
{
	siginfo_t si;
	struct wrusage wru;
	int st;
	pid_t pid;

	switch (pid = fork()) {
	case 0:
		exit(0x5a5a5a5a);
		/*NOTREACHED*/
	case -1:
		ATF_REQUIRE(pid > 0);
		__unreachable();
	default:
		ATF_REQUIRE(wait6(P_PID, pid, &st, WEXITED, &wru, &si) == pid);
		ATF_REQUIRE(WIFEXITED(st) && WEXITSTATUS(st) == 0x5a);
		ATF_REQUIRE(si.si_status == 0x5a5a5a5a);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_EXITED);
		printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
		    (uintmax_t)si.si_utime);
		break;
	}
}

ATF_TC(wait6_terminated);
ATF_TC_HEAD(wait6_terminated, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Test that wait6(2) handled terminated process and code");
}

ATF_TC_BODY(wait6_terminated, tc)
{
	siginfo_t si;
	struct wrusage wru;
	int st;
	pid_t pid;

	switch (pid = fork()) {
	case 0:
		sleep(100);
		/*FALLTHROUGH*/
	case -1:
		ATF_REQUIRE(pid > 0);
		__unreachable();
	default:
		ATF_REQUIRE(kill(pid, SIGTERM) == 0);
		ATF_REQUIRE(wait6(P_PID, pid, &st, WEXITED, &wru, &si) == pid);
		ATF_REQUIRE(WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);
		ATF_REQUIRE(si.si_status == SIGTERM);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_KILLED);
		printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
		    (uintmax_t)si.si_utime);
		break;
	}
}

ATF_TC(wait6_coredumped);
ATF_TC_HEAD(wait6_coredumped, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Test that wait6(2) handled coredumped process and code");
}

ATF_TC_BODY(wait6_coredumped, tc)
{
	siginfo_t si;
	struct wrusage wru;
	int st;
	pid_t pid;
	static const struct rlimit rl = { RLIM_INFINITY, RLIM_INFINITY };

	switch (pid = fork()) {
	case 0:
		ATF_REQUIRE(setrlimit(RLIMIT_CORE, &rl) == 0);
		*(char *)8 = 0;
		/*FALLTHROUGH*/
	case -1:
		ATF_REQUIRE(pid > 0);
		__unreachable();
	default:
		ATF_REQUIRE(wait6(P_PID, pid, &st, WEXITED, &wru, &si) == pid);
		ATF_REQUIRE(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV
		    && WCOREDUMP(st));
		ATF_REQUIRE(si.si_status == SIGSEGV);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_DUMPED);
		printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
		    (uintmax_t)si.si_utime);
		break;
	}
}

ATF_TC(wait6_stop_and_go);
ATF_TC_HEAD(wait6_stop_and_go, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Test that wait6(2) handled stopped/continued process and code");
}

ATF_TC_BODY(wait6_stop_and_go, tc)
{
	siginfo_t si;
	struct wrusage wru;
	int st;
	pid_t pid;
	static const struct rlimit rl = { 0, 0 };

	ATF_REQUIRE(setrlimit(RLIMIT_CORE, &rl) == 0);
	switch (pid = fork()) {
	case 0:
		sleep(100);
		/*FALLTHROUGH*/
	case -1:
		ATF_REQUIRE(pid > 0);
		__unreachable();
	default:
		ATF_REQUIRE(kill(pid, SIGSTOP) == 0);
		ATF_REQUIRE(wait6(P_PID, pid, &st, WSTOPPED, &wru, &si) == pid);
		ATF_REQUIRE(!WIFEXITED(st));
		ATF_REQUIRE(!WIFSIGNALED(st));
		ATF_REQUIRE(WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);
		ATF_REQUIRE(!WIFCONTINUED(st));
		ATF_REQUIRE(si.si_status == SIGSTOP);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_STOPPED);
		printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
		    (uintmax_t)si.si_utime);

		ATF_REQUIRE(kill(pid, SIGCONT) == 0);
		ATF_REQUIRE(wait6(P_PID, pid, &st, WCONTINUED, &wru, &si) == pid);
		ATF_REQUIRE(!WIFEXITED(st));
		ATF_REQUIRE(!WIFSIGNALED(st));
		ATF_REQUIRE(WIFCONTINUED(st));
		ATF_REQUIRE(!WIFSTOPPED(st));
		ATF_REQUIRE(si.si_status == SIGCONT);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_CONTINUED);
		printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
		    (uintmax_t)si.si_utime);

		ATF_REQUIRE(kill(pid, SIGQUIT) == 0);
		ATF_REQUIRE(wait6(P_PID, pid, &st, WEXITED, &wru, &si) == pid);
		ATF_REQUIRE(!WIFEXITED(st));
		ATF_REQUIRE(WIFSIGNALED(st) && WTERMSIG(st) == SIGQUIT);
		ATF_REQUIRE(!WIFSTOPPED(st));
		ATF_REQUIRE(!WIFCONTINUED(st));
		ATF_REQUIRE(si.si_status == SIGQUIT);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_KILLED);
		printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
		    (uintmax_t)si.si_utime);
		break;
	}
}

ATF_TC(wait6_stopgo_loop);
ATF_TC_HEAD(wait6_stopgo_loop, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Test that wait6(2) handled stopped/continued process loop");
}

ATF_TC_BODY(wait6_stopgo_loop, tc)
{
	siginfo_t si;
	struct wrusage wru;
	int st;
	pid_t pid;
	static const struct rlimit rl = { 0, 0 };
	size_t N = 100;

	ATF_REQUIRE(setrlimit(RLIMIT_CORE, &rl) == 0);
	switch (pid = fork()) {
	case 0:
		sleep(100);
		/*FALLTHROUGH*/
	case -1:
		ATF_REQUIRE(pid > 0);
		__unreachable();
	}

	printf("Before loop of SIGSTOP/SIGCONT sequence %zu times\n", N);
	while (N --> 0) {
		ATF_REQUIRE(kill(pid, SIGSTOP) == 0);
		ATF_REQUIRE(wait6(P_PID, pid, &st, WSTOPPED, &wru, &si) == pid);
		ATF_REQUIRE(!WIFEXITED(st));
		ATF_REQUIRE(!WIFSIGNALED(st));
		ATF_REQUIRE(WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);
		ATF_REQUIRE(!WIFCONTINUED(st));
		ATF_REQUIRE(si.si_status == SIGSTOP);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_STOPPED);

		ATF_REQUIRE(kill(pid, SIGCONT) == 0);
		ATF_REQUIRE(wait6(P_PID, pid, &st, WCONTINUED, &wru, &si) == pid);
		ATF_REQUIRE(!WIFEXITED(st));
		ATF_REQUIRE(!WIFSIGNALED(st));
		ATF_REQUIRE(WIFCONTINUED(st));
		ATF_REQUIRE(!WIFSTOPPED(st));
		ATF_REQUIRE(si.si_status == SIGCONT);
		ATF_REQUIRE(si.si_pid == pid);
		ATF_REQUIRE(si.si_uid == getuid());
		ATF_REQUIRE(si.si_code == CLD_CONTINUED);
	}
	ATF_REQUIRE(kill(pid, SIGQUIT) == 0);
	ATF_REQUIRE(wait6(P_PID, pid, &st, WEXITED, &wru, &si) == pid);
	ATF_REQUIRE(!WIFEXITED(st));
	ATF_REQUIRE(WIFSIGNALED(st) && WTERMSIG(st) == SIGQUIT);
	ATF_REQUIRE(!WIFSTOPPED(st));
	ATF_REQUIRE(!WIFCONTINUED(st));
	ATF_REQUIRE(si.si_status == SIGQUIT);
	ATF_REQUIRE(si.si_pid == pid);
	ATF_REQUIRE(si.si_uid == getuid());
	ATF_REQUIRE(si.si_code == CLD_KILLED);
	printf("user: %ju system: %ju\n", (uintmax_t)si.si_utime,
	    (uintmax_t)si.si_utime);
}

static void
on_alarm(int signo)
{
	(void)signo;
}

static void
set_alarm(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_alarm; /* no SA_RESTART */
	ATF_REQUIRE(sigaction(SIGALRM, &sa, NULL) == 0);
	(void)alarm(10);
}

static pid_t
fork_idle(void)
{
	pid_t pid;

	ATF_REQUIRE((pid = fork()) != -1);
	if (pid == 0)
		for (;;)
			pause();
	return pid;
}

static void
kill_idle(pid_t pid)
{
	int st;

	ATF_REQUIRE(kill(pid, SIGKILL) == 0);
	ATF_REQUIRE(waitpid(pid, &st, 0) == pid);
	ATF_CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
}

static void
stop_idle(pid_t pid)
{
	int st;

	ATF_REQUIRE(kill(pid, SIGSTOP) == 0);
	ATF_REQUIRE(waitpid(pid, &st, WUNTRACED) == pid);
	ATF_REQUIRE(WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);
}

ATF_TC(wait6_continued_wakeup);
ATF_TC_HEAD(wait6_continued_wakeup, tc)
{
	atf_tc_set_md_var(tc, "descr", "Test that wait6(2) returns when a "
	    "child is continued while it sleeps");
}

ATF_TC_BODY(wait6_continued_wakeup, tc)
{
	pid_t pid, other;
	int st;

	pid = fork_idle();
	stop_idle(pid);

	/* Keep the helper alive so its exit cannot wake the wait. */
	ATF_REQUIRE((other = fork()) != -1);
	if (other == 0) {
		sleep(1);
		(void)kill(pid, SIGCONT);
		for (;;)
			pause();
	}

	set_alarm();
	ATF_CHECK_EQ_MSG(waitpid(pid, &st, WCONTINUED), pid, "%s",
	    strerror(errno));
	(void)alarm(0);
	ATF_CHECK(WIFCONTINUED(st));

	kill_idle(other);
	kill_idle(pid);
}

ATF_TC(wait_tracer_exit);
ATF_TC_HEAD(wait_tracer_exit, tc)
{
	atf_tc_set_md_var(tc, "descr", "Test that waitpid(2) returns when a "
	    "tracer exits that has not collected the dead child");
}

ATF_TC_BODY(wait_tracer_exit, tc)
{
	pid_t pid, middle;
	int fd[2], st;
	char c = 0;

	pid = fork_idle();
	ATF_REQUIRE(pipe(fd) == 0);

	/* The tracer is not our child, so its exit cannot wake our wait. */
	ATF_REQUIRE((middle = fork()) != -1);
	if (middle == 0) {
		(void)close(fd[0]);
		switch (fork()) {
		case -1:
			_exit(1);
		case 0:
			break;
		default:
			_exit(0);
		}
		if (ptrace(PT_ATTACH, pid, NULL, 0) == 0 &&
		    waitpid(pid, &st, 0) == pid && WIFSTOPPED(st) &&
		    kill(pid, SIGKILL) == 0 &&
		    wait6(P_PID, pid, &st, WEXITED | WNOWAIT, NULL, NULL) == pid)
			c = 1;
		(void)write(fd[1], &c, 1);
		(void)close(fd[1]);
		sleep(1);
		_exit(0);
	}
	(void)close(fd[1]);
	ATF_REQUIRE(waitpid(middle, &st, 0) == middle);
	ATF_REQUIRE_EQ(st, 0);
	ATF_REQUIRE(read(fd[0], &c, 1) == 1);
	(void)close(fd[0]);
	ATF_REQUIRE_MSG(c == 1, "the tracer failed");

	set_alarm();
	ATF_CHECK_EQ_MSG(waitpid(pid, &st, 0), pid, "%s", strerror(errno));
	(void)alarm(0);
	ATF_CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
}

ATF_TC(wait6_continued_second);
ATF_TC_HEAD(wait6_continued_second, tc)
{
	atf_tc_set_md_var(tc, "descr", "Test that wait6(2) reports a "
	    "continued child when an older one runs");
}

ATF_TC_BODY(wait6_continued_second, tc)
{
	pid_t older, pid;
	int st;

	older = fork_idle();
	pid = fork_idle();
	stop_idle(pid);
	ATF_REQUIRE(kill(pid, SIGCONT) == 0);

	ATF_CHECK_EQ(wait6(P_ALL, 0, &st, WCONTINUED | WNOHANG, NULL, NULL),
	    pid);
	ATF_CHECK(WIFCONTINUED(st));
	ATF_CHECK_EQ(wait6(P_ALL, 0, &st, WCONTINUED | WNOHANG, NULL, NULL), 0);

	kill_idle(pid);
	kill_idle(older);
}

ATF_TC(wait6_stopped_after_continued);
ATF_TC_HEAD(wait6_stopped_after_continued, tc)
{
	atf_tc_set_md_var(tc, "descr", "Test that a stopped child is still "
	    "reported after one that was continued has been");
}

ATF_TC_BODY(wait6_stopped_after_continued, tc)
{
	pid_t older, pid;
	int st;

	older = fork_idle();
	pid = fork_idle();
	stop_idle(older);
	ATF_REQUIRE(kill(older, SIGCONT) == 0);
	ATF_REQUIRE_EQ(wait6(P_PID, older, &st, WCONTINUED, NULL, NULL), older);
	ATF_REQUIRE(WIFCONTINUED(st));

	ATF_REQUIRE(kill(pid, SIGSTOP) == 0);
	ATF_REQUIRE_EQ(wait6(P_PID, pid, &st, WSTOPPED | WNOWAIT, NULL, NULL),
	    pid);
	ATF_CHECK_EQ(waitpid(WAIT_ANY, &st, WUNTRACED | WNOHANG), pid);
	ATF_CHECK(WIFSTOPPED(st));

	kill_idle(pid);
	kill_idle(older);
}

ATF_TC(wait_attached_stopped);
ATF_TC_HEAD(wait_attached_stopped, tc)
{
	atf_tc_set_md_var(tc, "descr", "Test that a stopped child is "
	    "reported again when its parent attaches to it");
}

ATF_TC_BODY(wait_attached_stopped, tc)
{
	pid_t older, pid;
	int st;

	older = fork_idle();
	pid = fork_idle();
	stop_idle(pid);
	ATF_REQUIRE(ptrace(PT_ATTACH, pid, NULL, 0) == 0);

	ATF_CHECK_EQ(waitpid(WAIT_ANY, &st, WNOHANG), pid);
	ATF_CHECK(WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);

	kill_idle(pid);
	kill_idle(older);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, wait6_invalid);
	ATF_TP_ADD_TC(tp, wait6_exited);
	ATF_TP_ADD_TC(tp, wait6_terminated);
	ATF_TP_ADD_TC(tp, wait6_coredumped);
	ATF_TP_ADD_TC(tp, wait6_stop_and_go);
	ATF_TP_ADD_TC(tp, wait6_stopgo_loop);
	ATF_TP_ADD_TC(tp, wait6_continued_wakeup);
	ATF_TP_ADD_TC(tp, wait_tracer_exit);
	ATF_TP_ADD_TC(tp, wait6_continued_second);
	ATF_TP_ADD_TC(tp, wait6_stopped_after_continued);
	ATF_TP_ADD_TC(tp, wait_attached_stopped);

	return atf_no_error();
}
