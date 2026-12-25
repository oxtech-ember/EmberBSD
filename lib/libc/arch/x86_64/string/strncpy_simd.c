/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>

#undef strncpy

char	*__stpncpy(char *restrict, const char *restrict, size_t);

char *
strncpy(char *restrict dst, const char *restrict src, size_t len)
{
	__stpncpy(dst, src, len);
	return dst;
}
