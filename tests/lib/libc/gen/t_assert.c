/* $NetBSD: t_assert.c,v 1.3 2017/01/10 15:17:57 christos Exp $ */

/*-
 * Copyright (c) 2011 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Jukka Ruohonen.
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
__RCSID("$NetBSD: t_assert.c,v 1.3 2017/01/10 15:17:57 christos Exp $");

#include <sys/types.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>

#include <assert.h>
#include <atf-c.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void
disable_corefile(void)
{
	struct rlimit limits;

	limits.rlim_cur = 0;
	limits.rlim_max = 0;

	ATF_REQUIRE(setrlimit(RLIMIT_CORE, &limits) == 0);
}

static void		handler(int);

static void
handler(int signo)
{
	/* Nothing. */
}

struct pt {
	int x, y;
};

#define	NDEBUG
#include <assert.h>

ATF_TC_WITHOUT_HEAD(assert_false);
ATF_TC_BODY(assert_false, tc)
{
	int evaluated = 0;

	assert((struct pt){ 1, ++evaluated }.y == 99);
	ATF_CHECK_EQ(evaluated, 0);
}

#undef	NDEBUG
#include <assert.h>

/* C23 7.2.1: include the complete expression in the diagnostic. */
ATF_TC_WITHOUT_HEAD(assert_true);
ATF_TC_BODY(assert_true, tc)
{
	struct sigaction sa;
	static const char want[] = "(struct pt){ 1, 2 }.y == 3";
	char out[512];
	ssize_t n;
	size_t len = 0;
	int fd[2], sta;
	pid_t pid;

	assert((struct pt){ 1, 2 }.y == 2);

	ATF_REQUIRE(pipe(fd) == 0);
	pid = fork();
	ATF_REQUIRE(pid >= 0);
	if (pid == 0) {
		disable_corefile();
		ATF_REQUIRE(dup2(fd[1], STDERR_FILENO) != -1);
		(void)close(fd[1]);
		(void)memset(&sa, 0, sizeof(sa));
		sa.sa_handler = handler;
		(void)sigemptyset(&sa.sa_mask);
		ATF_REQUIRE(sigaction(SIGABRT, &sa, NULL) == 0);
		(void)close(fd[0]);
		assert((struct pt){ 1, 2 }.y == 3);
		_exit(EXIT_SUCCESS);
	}
	(void)close(fd[1]);
	while (len < sizeof(out) - 1 &&
	    (n = read(fd[0], out + len, sizeof(out) - 1 - len)) > 0)
		len += (size_t)n;
	out[len] = '\0';
	(void)close(fd[0]);
	ATF_REQUIRE(waitpid(pid, &sta, 0) == pid);
	ATF_CHECK_MSG(WIFSIGNALED(sta) && WTERMSIG(sta) == SIGABRT,
	    "assert did not abort");
	ATF_CHECK_MSG(strstr(out, want) != NULL,
	    "message \"%s\" lacks \"%s\"", out, want);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, assert_false);
	ATF_TP_ADD_TC(tp, assert_true);

	return atf_no_error();
}
