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
	char dst[16];

	ATF_CHECK_EQ(strnlen("abc", SIZE_MAX), 3);
	ATF_CHECK_EQ(strncmp("abc", "abc", SIZE_MAX), 0);
	ATF_CHECK(strncmp("abc", "abd", SIZE_MAX) < 0);

	memset(dst, 0xa5, sizeof(dst));
	ATF_CHECK_EQ(strlcpy(dst, "abc", SIZE_MAX), 3);
	ATF_CHECK_STREQ(dst, "abc");

	memset(dst, 0xa5, sizeof(dst));
	strcpy(dst, "x");
	ATF_CHECK_EQ(strlcat(dst, "abc", SIZE_MAX), 4);
	ATF_CHECK_STREQ(dst, "xabc");

	memset(dst, 0xa5, sizeof(dst));
	strcpy(dst, "x");
	ATF_CHECK_EQ_FN(strncat(dst, "abc", SIZE_MAX), dst);
	ATF_CHECK_STREQ(dst, "xabc");
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, huge_bounds);
	return atf_no_error();
}
