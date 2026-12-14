/*
 * Copyright (c) 2026 The aiBSD contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/* Run each group in one module load. No persistent test interfaces. */

#include <sys/param.h>
#include <sys/module.h>
#include <sys/swap.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <atf-c.h>

static void
run(const atf_tc_t *tc, const char *name)
{
	char path[MAXPATHLEN];
	modctl_load_t params = {
		.ml_filename = path,
		.ml_flags = MODCTL_NO_PROP,
	};

	if (modctl(MODCTL_EXISTS, 0) == -1) {
		if (errno == ENOSYS || errno == EPERM)
			atf_tc_skip("Module loading unavailable");
		atf_tc_fail("modctl: %s", strerror(errno));
	}
	int len = snprintf(path, sizeof(path), "%s/%s/%s.kmod",
	    atf_tc_get_config_var(tc, "srcdir"), name, name);
	ATF_REQUIRE(len > 0 && (size_t)len < sizeof(path));
	ATF_REQUIRE_MSG(modctl(MODCTL_LOAD, &params) == 0,
	    "load %s: %s", path, strerror(errno));
	ATF_REQUIRE_MSG(modctl(MODCTL_UNLOAD, __UNCONST(name)) == 0,
	    "unload %s: %s", name, strerror(errno));
}

ATF_TC(uncached);
ATF_TC_HEAD(uncached, tc)
{
	atf_tc_set_md_var(tc, "descr", "Check RAM across uncached mappings");
	atf_tc_set_md_var(tc, "require.user", "root");
}
ATF_TC_BODY(uncached, tc)
{
	run(tc, "uncached_tester");
}

ATF_TC(swap_slots);
ATF_TC_HEAD(swap_slots, tc)
{
	atf_tc_set_md_var(tc, "descr", "Check swap slots on wire and truncate");
	atf_tc_set_md_var(tc, "require.user", "root");
}
ATF_TC_BODY(swap_slots, tc)
{
	int n = swapctl(SWAP_NSWAP, NULL, 0);
	if (n == 0 || (n == -1 && errno == ENOSYS))
		atf_tc_skip("No active swap device");
	ATF_REQUIRE_MSG(n > 0, "swapctl: %s", strerror(errno));
	run(tc, "swap_tester");
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, uncached);
	ATF_TP_ADD_TC(tp, swap_slots);
	return atf_no_error();
}
