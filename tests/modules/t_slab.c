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

/* Run LinuxKPI allocator checks on the loaded kernel. */

#include <sys/cdefs.h>
__RCSID("$NetBSD$");

#include <sys/param.h>
#include <sys/module.h>
#include <sys/sysctl.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <atf-c.h>

#define MODULE_NAME "slab_tester"

static void
run(const atf_tc_t *tc)
{
	char path[MAXPATHLEN], result[256];
	modctl_load_t params = {
		.ml_filename = path,
		.ml_flags = MODCTL_NO_PROP,
	};
	size_t len = sizeof(result);
	int slen, error, run_error, result_error;
	bool loaded = false;
	int value = 1;

	slen = snprintf(path, sizeof(path), "%s/%s/%s.kmod",
	    atf_tc_get_config_var(tc, "srcdir"), MODULE_NAME, MODULE_NAME);
	ATF_REQUIRE(slen > 0 && (size_t)slen < sizeof(path));
	error = modctl(MODCTL_LOAD, &params);
	if (error != 0 && errno != EEXIST)
		atf_tc_skip("LinuxKPI module or test module unavailable: %s",
		    strerror(errno));
	loaded = error == 0;
	run_error = sysctlbyname("kern.slab_test.run", NULL, NULL, &value,
	    sizeof(value));
	result_error = sysctlbyname("kern.slab_test.result", result, &len,
	    NULL, 0);
	if (loaded && modctl(MODCTL_UNLOAD, __UNCONST(MODULE_NAME)) != 0 &&
	    run_error == 0)
		run_error = -1;
	ATF_REQUIRE_MSG(result_error == 0, "read test result: %s",
	    strerror(errno));
	ATF_CHECK_STREQ_MSG(result, "ok", "%s", result);
	ATF_REQUIRE_MSG(run_error == 0, "run slab test: %s", result);
}

ATF_TC(contract);
ATF_TC_HEAD(contract, tc)
{
	atf_tc_set_md_var(tc, "descr", "Check LinuxKPI allocation contracts");
	atf_tc_set_md_var(tc, "require.user", "root");
	atf_tc_set_md_var(tc, "timeout", "120");
}
ATF_TC_BODY(contract, tc)
{
	run(tc);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, contract);
	return atf_no_error();
}
