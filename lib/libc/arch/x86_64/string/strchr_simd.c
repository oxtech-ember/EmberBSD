/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>

char	*__strchrnul(const char *, int);

/* strchrnul() finds the character or the end; tell the two apart. */
char *
strchr(const char *s, int c)
{
	char *p = __strchrnul(s, c);

	return *p == (char)c ? p : NULL;
}

__strong_alias(index, strchr)
