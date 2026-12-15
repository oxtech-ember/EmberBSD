/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/* Get the C23 interface from <stdlib.h> and link with libc alone. */
#define	_ISOC23_SOURCE
#include <stdlib.h>
#include <atf-c.h>

static int runs;

static void
run(void)
{

	runs++;
}

ATF_TC_WITHOUT_HEAD(once);
ATF_TC_BODY(once, tc)
{
	once_flag flag = ONCE_FLAG_INIT;

	call_once(&flag, run);
	call_once(&flag, run);
	ATF_CHECK_EQ(runs, 1);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, once);

	return atf_no_error();
}
