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
 * UVM reclaim hooks under real memory pressure, tested in the kernel
 * by the reclaim_tester module.
 */

#include <sys/cdefs.h>
__RCSID("$NetBSD$");

#include <sys/param.h>
#include <sys/module.h>
#include <sys/sysctl.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <atf-c.h>

#define	MODULE_NAME	"reclaim_tester"

static void
run(const atf_tc_t *tc, int n)
{
	char path[MAXPATHLEN];
	modctl_load_t params = {
		.ml_filename = path,
		.ml_flags = MODCTL_NO_PROP,
	};
	char result[256];
	size_t len = sizeof(result);
	int slen;

	slen = snprintf(path, sizeof(path), "%s/%s/%s.kmod",
	    atf_tc_get_config_var(tc, "srcdir"), MODULE_NAME, MODULE_NAME);
	ATF_REQUIRE(slen > 0 && (size_t)slen < sizeof(path));
	if (modctl(MODCTL_LOAD, &params) != 0)
		atf_tc_skip("loading '%s' module failed: %s", MODULE_NAME,
		    strerror(errno));
	ATF_REQUIRE_EQ_MSG(sysctlbyname("kern.reclaim_test.run", NULL,
		NULL, &n, sizeof(n)), 0, "run: %s", strerror(errno));
	ATF_REQUIRE_EQ(sysctlbyname("kern.reclaim_test.result", result,
		&len, NULL, 0), 0);
	if (strncmp(result, "skip: ", 6) == 0)
		atf_tc_skip("%s", result + 6);
	ATF_CHECK_STREQ_MSG(result, "ok", "%s", result);
	ATF_REQUIRE_MSG(modctl(MODCTL_UNLOAD, __UNCONST(MODULE_NAME)) == 0,
	    "unload %s: %s", MODULE_NAME, strerror(errno));
}

ATF_TC(pressure);
ATF_TC_HEAD(pressure, tc)
{
	atf_tc_set_md_var(tc, "descr", "Under memory pressure the page "
	    "daemon calls a registered reclaim hook and memory comes back");
	atf_tc_set_md_var(tc, "require.user", "root");
	atf_tc_set_md_var(tc, "timeout", "120");
}
ATF_TC_BODY(pressure, tc)
{
	if (!atf_tc_get_config_var_as_bool_wd(tc, "allow_memory_pressure", false))
		atf_tc_skip("Set allow_memory_pressure=true in an isolated VM");
	run(tc, 1);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, pressure);
	return atf_no_error();
}
