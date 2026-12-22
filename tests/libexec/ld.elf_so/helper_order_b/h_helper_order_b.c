/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

extern void order_fini(char);

static void __attribute__((__destructor__))
fini(void)
{

	order_fini('b');
}
