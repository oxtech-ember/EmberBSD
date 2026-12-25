/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>

#undef strncat

void	*__memccpy(void *restrict, const void *restrict, int, size_t);

/* memccpy() copies the NUL if it comes within n bytes; else add one. */
char *
strncat(char *restrict dst, const char *restrict src, size_t n)
{
	char *to = dst + strlen(dst);

	if (__memccpy(to, src, '\0', n) == NULL)
		to[n] = '\0';
	return dst;
}
