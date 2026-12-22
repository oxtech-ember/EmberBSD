/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * This program is linked to two libraries that both define next_both():
 * weakly (returning 1) in the one loaded first, strongly (returning 2)
 * in the other.  Whichever way it is looked up, the strong one counts.
 */

#include <sys/cdefs.h>

#include <atf-c.h>
#include <dlfcn.h>

int next_both(void);
int next_weak(void);
int next_strong(void);

static int
call(void *handle, const char *name)
{
	int (*f)(void);

	f = (int (*)(void))dlsym(handle, name);
	ATF_REQUIRE_MSG(f != NULL, "%s: %s", name, dlerror());
	return (*f)();
}

ATF_TC(strong);
ATF_TC_HEAD(strong, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "a strong definition is preferred to an earlier weak one");
}
ATF_TC_BODY(strong, tc)
{
	/* Uses both libraries, so that both are loaded. */
	ATF_REQUIRE_EQ(next_weak(), 1);
	ATF_REQUIRE_EQ(next_strong(), 2);

	ATF_CHECK_EQ(next_both(), 2);
	ATF_CHECK_EQ(call(RTLD_DEFAULT, "next_both"), 2);
	ATF_CHECK_EQ(call(RTLD_NEXT, "next_both"), 2);
	ATF_CHECK_EQ(call(RTLD_SELF, "next_both"), 2);
}

ATF_TC(weak);
ATF_TC_HEAD(weak, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "a weak definition is found if there is no strong one");
}
ATF_TC_BODY(weak, tc)
{

	ATF_CHECK_EQ(call(RTLD_DEFAULT, "next_weak"), 1);
	ATF_CHECK_EQ(call(RTLD_NEXT, "next_weak"), 1);
	ATF_CHECK_EQ(call(RTLD_SELF, "next_weak"), 1);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, strong);
	ATF_TP_ADD_TC(tp, weak);

	return atf_no_error();
}
