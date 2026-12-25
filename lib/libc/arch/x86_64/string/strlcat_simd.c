/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "namespace.h"

#include <string.h>

__weak_alias(strlcat, _strlcat)

void	*__memchr(const void *, int, size_t);
size_t	__strlcpy(char *restrict, const char *restrict, size_t);

size_t
strlcat(char *restrict dst, const char *restrict src, size_t size)
{
	char *end = __memchr(dst, '\0', size);
	size_t len;

	if (end == NULL)
		return size + strlen(src);
	len = (size_t)(end - dst);
	return len + __strlcpy(end, src, size - len);
}
