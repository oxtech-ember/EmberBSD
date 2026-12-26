/* $NetBSD: h_exit.c,v 1.1 2010/07/16 15:42:53 jmmv Exp $ */

/*
 * Copyright (c) 2008 The NetBSD Foundation, Inc.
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
__COPYRIGHT("@(#) Copyright (c) 2008\
 The NetBSD Foundation, inc. All rights reserved.");
__RCSID("$NetBSD: h_exit.c,v 1.1 2010/07/16 15:42:53 jmmv Exp $");

#include <sys/wait.h>

#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

/*
 * With an argument: the last thread to call pthread_exit() ends the
 * process as exit(0) would, so the atexit handler runs and the
 * buffered output is flushed.
 *	thread	the main thread exits first, then the second thread
 *	fork	a thread forks; the child's only thread exits
 */
static void
handler(void)
{

	printf("atexit\n");
}

static void *
second(void *arg)
{

	(void)arg;
	usleep(100000);
	printf("second ");
	pthread_exit(NULL);
}

static void *
forker(void *arg)
{
	pid_t pid;
	int status;

	(void)arg;
	fflush(stdout);
	if ((pid = fork()) == -1)
		err(EXIT_FAILURE, "fork");
	if (pid == 0) {
		atexit(handler);
		printf("child ");
		pthread_exit(NULL);
	}
	if (waitpid(pid, &status, 0) != pid)
		err(EXIT_FAILURE, "waitpid");
	exit(WIFEXITED(status) ? WEXITSTATUS(status) : EXIT_FAILURE);
}

int
main(int argc, char **argv)
{
	pthread_t t;

	if (argc > 1) {
		int error;

		if (strcmp(argv[1], "thread") == 0) {
			atexit(handler);
			error = pthread_create(&t, NULL, second, NULL);
			if (error)
				errc(EXIT_FAILURE, error, "pthread_create");
			pthread_exit(NULL);
		}
		if (strcmp(argv[1], "fork") != 0)
			errx(EXIT_FAILURE, "expected thread or fork");
		error = pthread_create(&t, NULL, forker, NULL);
		if (error)
			errc(EXIT_FAILURE, error, "pthread_create");
		/* Keep two active threads until fork resets the child count. */
		(void)pthread_join(t, NULL);
		errx(EXIT_FAILURE, "forker returned");
	}

	printf("Test of pthread_exit() in main thread only.\n");

	pthread_exit(NULL);

	printf("You shouldn't see this.");
	exit(1);
}
