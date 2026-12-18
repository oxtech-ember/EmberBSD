/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/*
 * POSIX sig2str and str2sig: signal numbers to names and back.
 *
 * The named signals below SIGRTMIN use sys_signame's names; the
 * real-time ones are RTMIN, RTMIN+n up to the midpoint, RTMAX-m above
 * it and RTMAX, as POSIX requires.  str2sig accepts those, decimal
 * numbers, and as extensions a "SIG" prefix, any letter case and the
 * historical RTn names of sys_signame.
 */

#include <sys/cdefs.h>

#include "namespace.h"

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

int
sig2str(int signum, char *str)
{

	if (signum <= 0 || signum >= NSIG)
		return -1;
	if (signum < SIGRTMIN)
		(void)strlcpy(str, sys_signame[signum], SIG2STR_MAX);
	else if (signum == SIGRTMIN)
		(void)strlcpy(str, "RTMIN", SIG2STR_MAX);
	else if (signum == SIGRTMAX)
		(void)strlcpy(str, "RTMAX", SIG2STR_MAX);
	else if (signum <= (SIGRTMIN + SIGRTMAX) / 2)
		(void)snprintf_ss(str, SIG2STR_MAX, "RTMIN+%d",
		    signum - SIGRTMIN);
	else
		(void)snprintf_ss(str, SIG2STR_MAX, "RTMAX-%d",
		    SIGRTMAX - signum);
	return 0;
}

/* A plain decimal number (digits only), or -1. */
static int
decimal(const char *s)
{
	int n = 0;

	if (*s == '\0')
		return -1;
	for (; *s != '\0'; s++) {
		if (!isdigit((unsigned char)*s))
			return -1;
		n = n * 10 + (*s - '0');
		if (n >= NSIG)
			return -1;
	}
	return n;
}

int
str2sig(const char *__restrict str, int *__restrict pnum)
{
	int n, sig;

	if (strncasecmp(str, "SIG", 3) == 0)
		str += 3;

	if (strncasecmp(str, "RTMIN", 5) == 0 ||
	    strncasecmp(str, "RTMAX", 5) == 0) {
		sig = toupper((unsigned char)str[4]) == 'X' ? SIGRTMAX :
		    SIGRTMIN;
		if (str[5] == '\0') {
			*pnum = sig;
			return 0;
		}
		if (str[5] != (sig == SIGRTMIN ? '+' : '-') ||
		    (n = decimal(str + 6)) <= 0 || n > SIGRTMAX - SIGRTMIN)
			return -1;
		*pnum = sig == SIGRTMIN ? sig + n : sig - n;
		return 0;
	}

	if (isdigit((unsigned char)*str)) {
		if ((n = decimal(str)) <= 0)
			return -1;
		*pnum = n;
		return 0;
	}

	for (sig = 1; sig < NSIG; sig++) {
		if (strcasecmp(str, sys_signame[sig]) == 0) {
			*pnum = sig;
			return 0;
		}
	}
	return -1;
}
