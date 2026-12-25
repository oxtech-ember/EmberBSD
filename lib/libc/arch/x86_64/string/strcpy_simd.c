/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>

#undef strcpy

char	*__stpcpy(char *restrict, const char *restrict);

char *
strcpy(char *restrict dst, const char *restrict src)
{
	__stpcpy(dst, src);
	return dst;
}
