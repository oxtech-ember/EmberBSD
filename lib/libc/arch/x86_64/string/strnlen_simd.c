/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <string.h>

void	*__memchr(const void *, int, size_t);

size_t
strnlen(const char *s, size_t maxlen)
{
	const char *end = __memchr(s, '\0', maxlen);

	return end == NULL ? maxlen : (size_t)(end - s);
}
