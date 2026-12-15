/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * C23 7.24.1.3 strfromd, strfromf and strfroml.
 *
 * The standard defines each as snprintf(s, n, format, fp) with a format
 * of only "%", an optional ".precision" and one of a A e E f F g G; the
 * function, not a length modifier, names the type.  So they are exactly
 * that: the format is checked, and snprintf renders the number.  Its
 * output, locale decimal point and rounding stay the printf family's.
 *
 * Any other format is undefined behavior in C23.  Here it fails with
 * EINVAL, writing nothing beyond an empty string; a precision past
 * INT_MAX fails with EOVERFLOW, as snprintf does for a result that long.
 */

#include <sys/cdefs.h>

#include "namespace.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * Check fmt.  Returns its conversion character and sets *prec (-1 when
 * there is no precision), or returns 0 with errno set.
 */
static char
strfrom_format(const char *fmt, int *prec)
{
	const char *p = fmt;

	*prec = -1;
	if (*p++ != '%')
		goto invalid;
	if (*p == '.') {
		*prec = 0;
		while (*++p >= '0' && *p <= '9') {
			if (*prec > (INT_MAX - (*p - '0')) / 10) {
				errno = EOVERFLOW;
				return 0;
			}
			*prec = *prec * 10 + (*p - '0');
		}
	}
	switch (*p) {
	case 'a': case 'A':
	case 'e': case 'E':
	case 'f': case 'F':
	case 'g': case 'G':
		if (p[1] == '\0')
			return *p;
		break;
	}

invalid:
	errno = EINVAL;
	return 0;
}

static int
strfrom_fail(char *s, size_t n)
{

	if (n > 0)
		s[0] = '\0';
	return -1;
}

/*
 * Literal formats only, so the compiler checks each against the type.
 */
#define	STRFROM_CASE(c, cs, len)					\
	case c:								\
		ret = prec >= 0 ?					\
		    snprintf(s, n, "%.*" len cs, prec, fp) :		\
		    snprintf(s, n, "%" len cs, fp);			\
		return ret < 0 ? strfrom_fail(s, n) : ret
#define	STRFROM_SWITCH(len)						\
	switch (conv) {							\
	STRFROM_CASE('a', "a", len);					\
	STRFROM_CASE('A', "A", len);					\
	STRFROM_CASE('e', "e", len);					\
	STRFROM_CASE('E', "E", len);					\
	STRFROM_CASE('f', "f", len);					\
	STRFROM_CASE('F', "F", len);					\
	STRFROM_CASE('g', "g", len);					\
	STRFROM_CASE('G', "G", len);					\
	default:							\
		return strfrom_fail(s, n);				\
	}

int
strfromd(char * __restrict s, size_t n, const char * __restrict fmt,
    double fp)
{
	int prec, ret;
	char conv = strfrom_format(fmt, &prec);

	STRFROM_SWITCH("")
}

int
strfromf(char * __restrict s, size_t n, const char * __restrict fmt,
    float fp)
{

	/* every float is a double: the conversion is exact */
	return strfromd(s, n, fmt, (double)fp);
}

int
strfroml(char * __restrict s, size_t n, const char * __restrict fmt,
    long double fp)
{
	int prec, ret;
	char conv = strfrom_format(fmt, &prec);

	STRFROM_SWITCH("L")
}
