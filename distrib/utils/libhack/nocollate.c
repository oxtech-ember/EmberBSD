/*	$NetBSD$	*/

/*
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Collation in the C locale, the only one install media have: characters
 * compare by value and each one is its own collating element.  The
 * functions of libc's collate.c, strcoll.c and wcscoll.c that the shell,
 * glob(3), fnmatch(3) and regcomp(3) use; libc's own would bring in the
 * loading of locales, and with it the real setlocale(3).
 */

#include <limits.h>
#include <locale.h>
#include <string.h>
#include <wchar.h>

int	_strcoll_l(const char *, const char *, locale_t);
size_t	__collate_collating_symbol(wchar_t *, size_t, const char *, size_t,
	    mbstate_t *, locale_t);
int	__collate_equiv_class(const char *, size_t, mbstate_t *, locale_t);
int	__collate_equiv_value(locale_t, const wchar_t *, size_t);
size_t	__collate_equiv_match(int, wchar_t *, size_t, wchar_t, const char *,
	    size_t, mbstate_t *, size_t *, locale_t);
void	__collate_equiv_foreach(int, void (*)(wchar_t, void *), void *,
	    locale_t);

int
strcoll(const char *s1, const char *s2)
{

	return strcmp(s1, s2);
}

int
_strcoll_l(const char *s1, const char *s2, locale_t loc)
{

	return strcmp(s1, s2);
}

__weak_alias(strcoll_l, _strcoll_l)

int
wcscoll(const wchar_t *s1, const wchar_t *s2)
{

	return wcscmp(s1, s2);
}

int
wcscoll_l(const wchar_t *s1, const wchar_t *s2, locale_t loc)
{

	return wcscmp(s1, s2);
}

/* [.x.]: a single character, or no collating element of this locale */
size_t
__collate_collating_symbol(wchar_t *dst, size_t dlen, const char *src,
    size_t slen, mbstate_t *ps, locale_t loc)
{

	if (slen == 0 || dlen < 1 || *src == '\0')
		return (size_t)-1;
	if (slen > 1 && src[1] != '\0')
		return 0;
	*dst = (unsigned char)*src;
	return 1;
}

/* [=x=]: a single character stands for itself */
int
__collate_equiv_class(const char *src, size_t slen, mbstate_t *ps,
    locale_t loc)
{

	return slen > 0 && *src != '\0' && (slen == 1 || src[1] == '\0') ?
	    0 : -1;
}

int
__collate_equiv_value(locale_t loc, const wchar_t *str, size_t len)
{

	return len == 1 && *str >= 0 && *str <= UCHAR_MAX ? (int)*str : -1;
}

/* There is no collation data: the caller compares the characters. */
size_t
__collate_equiv_match(int equiv_class, wchar_t *dst, size_t dlen,
    wchar_t start, const char *src, size_t slen, mbstate_t *ps,
    size_t *rlen, locale_t loc)
{

	return (size_t)-1;
}

void
__collate_equiv_foreach(int ec, void (*fn)(wchar_t, void *), void *arg,
    locale_t loc)
{

	if (ec >= 0 && ec <= UCHAR_MAX)
		fn((wchar_t)ec, arg);
}
