/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Use the public C23 declarations to bind the definitions to their
 * __isoc23_ symbols.  Only these wrappers opt in to binary %i input.
 */
#define _ISOC23_SOURCE

#include <sys/cdefs.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

#include "reentrant.h"
#include "setlocale_local.h"
#include "local.h"

#ifdef NARROW
#define CHAR_T		char
#define SCAN(a, b)	a ## b
#define SCAN_FILE	__svfscanf_x
#define SCAN_STRING	__vsscanf_x
#else
#define CHAR_T		wchar_t
#define SCAN(a, b)	a ## w ## b
#define SCAN_FILE	__vfwscanf_x
#define SCAN_STRING	__vswscanf_x
#endif

int
SCAN(vf, scanf_l)(FILE * __restrict fp, locale_t loc,
    const CHAR_T * __restrict fmt, va_list ap)
{
	return SCAN_FILE(fp, loc, fmt, ap, 1);
}

int
SCAN(vf, scanf)(FILE * __restrict fp, const CHAR_T * __restrict fmt, va_list ap)
{
	return SCAN_FILE(fp, _current_locale(), fmt, ap, 1);
}

int
SCAN(v, scanf_l)(locale_t loc, const CHAR_T * __restrict fmt, va_list ap)
{
	return SCAN_FILE(stdin, loc, fmt, ap, 1);
}

int
SCAN(v, scanf)(const CHAR_T * __restrict fmt, va_list ap)
{
	return SCAN_FILE(stdin, _current_locale(), fmt, ap, 1);
}

int
SCAN(vs, scanf_l)(const CHAR_T * __restrict str, locale_t loc,
    const CHAR_T * __restrict fmt, va_list ap)
{
	return SCAN_STRING(str, loc, fmt, ap, 1);
}

int
SCAN(vs, scanf)(const CHAR_T * __restrict str, const CHAR_T * __restrict fmt,
    va_list ap)
{
	return SCAN_STRING(str, _current_locale(), fmt, ap, 1);
}

int
SCAN(f, scanf_l)(FILE * __restrict fp, locale_t loc,
    const CHAR_T * __restrict fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = SCAN_FILE(fp, loc, fmt, ap, 1);
	va_end(ap);
	return ret;
}

int
SCAN(f, scanf)(FILE * __restrict fp, const CHAR_T * __restrict fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = SCAN_FILE(fp, _current_locale(), fmt, ap, 1);
	va_end(ap);
	return ret;
}

int
SCAN(, scanf_l)(locale_t loc, const CHAR_T * __restrict fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = SCAN_FILE(stdin, loc, fmt, ap, 1);
	va_end(ap);
	return ret;
}

int
SCAN(, scanf)(const CHAR_T * __restrict fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = SCAN_FILE(stdin, _current_locale(), fmt, ap, 1);
	va_end(ap);
	return ret;
}

int
SCAN(s, scanf_l)(const CHAR_T * __restrict str, locale_t loc,
    const CHAR_T * __restrict fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = SCAN_STRING(str, loc, fmt, ap, 1);
	va_end(ap);
	return ret;
}

int
SCAN(s, scanf)(const CHAR_T * __restrict str, const CHAR_T * __restrict fmt, ...)
{
	va_list ap;
	int ret;

	va_start(ap, fmt);
	ret = SCAN_STRING(str, _current_locale(), fmt, ap, 1);
	va_end(ap);
	return ret;
}
