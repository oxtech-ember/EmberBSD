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
#include <sys/types.h>
#include <fenv.h>
#include <math.h>

ATF_TC(halfway_neighbors);
ATF_TC_HEAD(halfway_neighbors, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "fmaf rounds sums beside halfway cases once, including subnormals");
}
ATF_TC_BODY(halfway_neighbors, tc)
{
	static const struct {
		float x, y, z;
		float nearest, downward, upward, towardzero;
	} cases[] = {
		{
		    -0x1.7dfddcp-14f, 0x1.5720cp-15f, 0x1.939dbep-4f,
		    0x1.939dbep-4f, 0x1.939dbcp-4f,
		    0x1.939dbep-4f, 0x1.939dbcp-4f
		},
		{
		    -0x1.0cbf16p-75f, -0x1.e7b75cp-76f, 0x1.53febcp-127f,
		    0x1.53fecp-127f, 0x1.53febcp-127f,
		    0x1.53fecp-127f, 0x1.53febcp-127f
		}
	};
	static const int modes[] = {
		FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO
	};
	float (*volatile call_fmaf)(float, float, float) = fmaf;
	int saved = fegetround();
	size_t i, j;

	ATF_REQUIRE(saved != -1);
	for (i = 0; i < __arraycount(cases); i++) {
		const float expected[] = {
			cases[i].nearest, cases[i].downward,
			cases[i].upward, cases[i].towardzero
		};

		for (j = 0; j < __arraycount(modes); j++) {
			ATF_REQUIRE_EQ(fesetround(modes[j]), 0);
			ATF_CHECK_EQ(call_fmaf(cases[i].x, cases[i].y,
			    cases[i].z), expected[j]);
		}
	}
	ATF_REQUIRE_EQ(fesetround(saved), 0);
}

ATF_TC(single_rounding);
ATF_TC_HEAD(single_rounding, tc)
{
	atf_tc_set_md_var(tc, "descr", "fma retains the low bits of the product");
}
ATF_TC_BODY(single_rounding, tc)
{
	double (*volatile call_fma)(double, double, double) = fma;

	/* Rounding the product before the addition would give zero. */
	ATF_CHECK_EQ(call_fma(1.0 + 0x1p-27, 1.0 - 0x1p-27, -1.0),
	    -0x1p-54);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, halfway_neighbors);
	ATF_TP_ADD_TC(tp, single_rounding);
	return atf_no_error();
}
