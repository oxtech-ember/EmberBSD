/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * <stdckdint.h> (C23 7.20): the result is the mathematical value when
 * it fits, else that value wrapped to the width of *result, and the
 * return value says which.  Operands of mixed signedness and a result
 * narrower or wider than the operands are all allowed.
 */

#include <stdckdint.h>

#include <atf-c.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

_Static_assert(__STDC_VERSION_STDCKDINT_H__ == 202311L, "version macro");

ATF_TC_WITHOUT_HEAD(arithmetic);
ATF_TC_BODY(arithmetic, tc)
{
	int r;
	unsigned u;
	unsigned char uc;
	int64_t wide;

	_Static_assert(_Generic(ckd_add(&r, 1, 1), bool: 1, default: 0),
	    "ckd_add returns bool");

	/* Use the mathematical result before conversion to the output type. */
	ATF_CHECK(!ckd_add(&u, -1, 2U));
	ATF_CHECK_EQ(u, 1);
	ATF_CHECK(!ckd_sub(&wide, INT_MIN, INT_MAX));
	ATF_CHECK_EQ(wide, (int64_t)INT_MIN - INT_MAX);
	ATF_CHECK(ckd_add(&r, INT_MAX, 1));
	ATF_CHECK_EQ(r, INT_MIN);
	ATF_CHECK(ckd_sub(&u, 0, 1));
	ATF_CHECK_EQ(u, UINT_MAX);
	ATF_CHECK(ckd_mul(&uc, 16, 16));
	ATF_CHECK_EQ(uc, 0);
	ATF_CHECK(ckd_mul(&wide, INT64_MIN, -1));
	ATF_CHECK_EQ(wide, INT64_MIN);
}

ATF_TC_WITHOUT_HEAD(evaluates_once);
ATF_TC_BODY(evaluates_once, tc)
{
	int r[2], i = 0, a = 2, b = 3;

	ATF_CHECK(!ckd_mul(&r[i++], a++, b++));
	ATF_CHECK_EQ(i, 1);
	ATF_CHECK_EQ(a, 3);
	ATF_CHECK_EQ(b, 4);
	ATF_CHECK_EQ(r[0], 6);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, arithmetic);
	ATF_TP_ADD_TC(tp, evaluates_once);
	return atf_no_error();
}
