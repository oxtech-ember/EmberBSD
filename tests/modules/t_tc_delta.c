/*-
 * Copyright (c) 2026 The EmberBSD contributors
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/param.h>

#include <atf-c.h>

#include "../../sys/kern/tc_delta.h"

ATF_TC(counter_delta);
ATF_TC_HEAD(counter_delta, tc)
{
	atf_tc_set_md_var(tc, "descr", "timecounter delta handles wide skew and wrap");
}
ATF_TC_BODY(counter_delta, tc)
{
	const uint64_t mask56 = (UINT64_C(1) << 56) - 1;
	uint64_t backwards, delta;

	/* A 56-bit GTMR reading two counts behind the windup. */
	delta = tc_counter_delta(100, 102, mask56, &backwards);
	ATF_CHECK_EQ(delta, 0);
	ATF_CHECK_EQ(backwards, 2);

	/* The same skew on a full 64-bit counter. */
	delta = tc_counter_delta(100, 102, UINT64_MAX, &backwards);
	ATF_CHECK_EQ(delta, 0);
	ATF_CHECK_EQ(backwards, 2);

	/* A real 56-bit wrap remains a small positive interval. */
	delta = tc_counter_delta(3, mask56 - 2, mask56, &backwards);
	ATF_CHECK_EQ(delta, 6);
	ATF_CHECK_EQ(backwards, 0);

	/* A real 64-bit wrap remains a small positive interval. */
	delta = tc_counter_delta(2, UINT64_MAX - 2, UINT64_MAX, &backwards);
	ATF_CHECK_EQ(delta, 5);
	ATF_CHECK_EQ(backwards, 0);

	/* 32-bit modulo behavior remains unchanged, including ambiguity. */
	delta = tc_counter_delta(3, UINT32_MAX - 1, UINT32_MAX, &backwards);
	ATF_CHECK_EQ(delta, 5);
	ATF_CHECK_EQ(backwards, 0);
	delta = tc_counter_delta(100, 102, UINT32_MAX, &backwards);
	ATF_CHECK_EQ(delta, UINT32_MAX - 1);
	ATF_CHECK_EQ(backwards, 0);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, counter_delta);
	return atf_no_error();
}
