/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

int next_both(void);
int next_weak(void);

__attribute__((__weak__)) int
next_both(void)
{

	return 1;
}

__attribute__((__weak__)) int
next_weak(void)
{

	return 1;
}
