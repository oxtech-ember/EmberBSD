/*-
 * Copyright (c) 2026 The aiBSD contributors
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * A function has one address in the whole process: what the program gets
 * with &, what a library finds, and what dlsym(3) returns.
 */

#include <atf-c.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>

ATF_TC(function_address);
ATF_TC_HEAD(function_address, tc)
{
	atf_tc_set_md_var(tc, "descr", "dlsym(3) returns the address the "
	    "program has for a function");
}
ATF_TC_BODY(function_address, tc)
{
	/*
	 * Taken in code: for a pointer in initialized data the linker may
	 * leave a relocation, and the program gets the library's address.
	 */
	ssize_t (*volatile readp)(int, void *, size_t) = read;
	void *self;

	ATF_CHECK_EQ_MSG((void *)readp, dlsym(RTLD_DEFAULT, "read"),
	    "&read %p, dlsym %p", (void *)readp, dlsym(RTLD_DEFAULT, "read"));

	ATF_REQUIRE((self = dlopen(NULL, RTLD_LAZY)) != NULL);
	ATF_CHECK_EQ_MSG((void *)readp, dlsym(self, "read"),
	    "&read %p, dlsym %p", (void *)readp, dlsym(self, "read"));

	/* Not in the program, whatever its PLT says. */
	ATF_CHECK_EQ(NULL, dlsym(NULL, "read"));
}

ATF_TC(function_call);
ATF_TC_HEAD(function_call, tc)
{
	atf_tc_set_md_var(tc, "descr", "The function that dlsym(3) returns "
	    "is the library's");
}
ATF_TC_BODY(function_call, tc)
{
	ssize_t (*next)(int, void *, size_t);
	ssize_t (*def)(int, void *, size_t);
	char c[2] = "";
	int fd[2];

	ATF_REQUIRE_EQ(0, pipe(fd));
	ATF_REQUIRE_EQ(2, write(fd[1], "ab", 2));

	ATF_REQUIRE((def = dlsym(RTLD_DEFAULT, "read")) != NULL);
	ATF_REQUIRE_EQ(1, def(fd[0], &c[0], 1));
	ATF_CHECK_EQ('a', c[0]);

	/* This one skips the program. */
	ATF_REQUIRE((next = dlsym(RTLD_NEXT, "read")) != NULL);
	ATF_REQUIRE_EQ(1, next(fd[0], &c[1], 1));
	ATF_CHECK_EQ('b', c[1]);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, function_address);
	ATF_TP_ADD_TC(tp, function_call);
	return atf_no_error();
}
