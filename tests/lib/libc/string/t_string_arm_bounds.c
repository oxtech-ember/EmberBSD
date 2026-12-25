/*-
 * Copyright (c) 2026 The EmberBSD Project.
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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.
 */

#include <atf-c.h>
#include <stdint.h>
#include <string.h>

ATF_TC(huge_bounds);
ATF_TC_HEAD(huge_bounds, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "bounded ARM string functions handle SIZE_MAX as a large limit");
}
ATF_TC_BODY(huge_bounds, tc)
{
	/* Call the actual libc entry points even with constant operands. */
	size_t (*volatile nlen)(const char *, size_t) = strnlen;
	int (*volatile ncmp)(const char *, const char *, size_t) = strncmp;
	size_t (*volatile lcpy)(char *, const char *, size_t) = strlcpy;
	size_t (*volatile lcat)(char *, const char *, size_t) = strlcat;
	char *(*volatile ncat)(char *, const char *, size_t) = strncat;
	char dst[16];

	ATF_CHECK_EQ(nlen("abc", SIZE_MAX), 3);
	ATF_CHECK_EQ(ncmp("abc", "abc", SIZE_MAX), 0);
	ATF_CHECK(ncmp("abc", "abd", SIZE_MAX) < 0);

	memset(dst, 0xa5, sizeof(dst));
	ATF_CHECK_EQ(lcpy(dst, "abc", SIZE_MAX), 3);
	ATF_CHECK_STREQ(dst, "abc");
	ATF_CHECK_EQ((unsigned char)dst[4], 0xa5);

	memset(dst, 0xa5, sizeof(dst));
	strcpy(dst, "x");
	ATF_CHECK_EQ(lcat(dst, "abc", SIZE_MAX), 4);
	ATF_CHECK_STREQ(dst, "xabc");
	ATF_CHECK_EQ((unsigned char)dst[5], 0xa5);

	memset(dst, 0xa5, sizeof(dst));
	strcpy(dst, "x");
	ATF_CHECK(ncat(dst, "abc", SIZE_MAX) == dst);
	ATF_CHECK_STREQ(dst, "xabc");
	ATF_CHECK_EQ((unsigned char)dst[5], 0xa5);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, huge_bounds);
	return atf_no_error();
}
