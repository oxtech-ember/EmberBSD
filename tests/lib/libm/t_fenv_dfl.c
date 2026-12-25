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
#include <fenv.h>
#include <float.h>

ATF_TC(default_subnormals);
ATF_TC_HEAD(default_subnormals, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "the default floating-point environment preserves subnormals");
}
ATF_TC_BODY(default_subnormals, tc)
{
	volatile double min = DBL_MIN;
	volatile double half;

#if defined(__arm__) && __ARM_ARCH < 7
	atf_tc_skip("The default environment can flush subnormals before ARMv7");
#endif
	half = min / 2;
	ATF_CHECK_MSG(half > 0, "startup environment flushed %a", half);
	ATF_REQUIRE_EQ(fesetenv(FE_DFL_ENV), 0);
	half = min / 2;
	ATF_CHECK_MSG(half > 0, "default environment flushed %a", half);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, default_subnormals);
	return atf_no_error();
}
