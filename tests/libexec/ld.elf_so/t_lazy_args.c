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
 * The first call of a function in a shared library goes through the
 * dynamic linker, which looks the function up while the registers hold
 * its arguments.  They all have to arrive, the floating point ones too.
 */

#include <atf-c.h>

double	many_args(long, long, long, long, long, long, double, double, double,
	    double, double, double, double, double);

ATF_TC_WITHOUT_HEAD(first_call);
ATF_TC_BODY(first_call, tc)
{
	double first, second;

	first = many_args(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14);
	second = many_args(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14);
	ATF_CHECK_EQ_MSG(first, 1015, "first call: %g", first);
	ATF_CHECK_EQ_MSG(second, 1015, "second call: %g", second);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, first_call);
	return atf_no_error();
}
