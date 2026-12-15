/*	$NetBSD: inttypes.h,v 1.11 2015/01/16 18:35:59 christos Exp $	*/

/*-
 * Copyright (c) 2001 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Klaus Klein.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef _INTTYPES_H_
#define _INTTYPES_H_

#include <sys/cdefs.h>
#include <sys/featuretest.h>
#include <sys/inttypes.h>
#include <machine/ansi.h>

/*
 * C23 7.8.1 binary conversions.  The length modifier follows from the
 * type: hh, h and none for 8, 16 and 32 bits, l or ll for 64 (whichever
 * is 64 bits wide), the fast types by their limits, j for intmax_t and
 * t for uintptr_t, the unsigned ptrdiff_t on every port.
 */
#ifdef INT_FAST8_MAX
#define	__PRI_8		"hh"
#define	__PRI_16	"h"
#define	__PRI_32	""
#ifdef _LP64
#define	__PRI_64	"l"
#else
#define	__PRI_64	"ll"
#endif
#if INT_FAST8_MAX == 0x7f
#define	__PRI_FAST8	__PRI_8
#elif INT_FAST8_MAX == 0x7fff
#define	__PRI_FAST8	__PRI_16
#elif INT_FAST8_MAX == 0x7fffffff
#define	__PRI_FAST8	__PRI_32
#else
#define	__PRI_FAST8	__PRI_64
#endif
#if INT_FAST16_MAX == 0x7fff
#define	__PRI_FAST16	__PRI_16
#elif INT_FAST16_MAX == 0x7fffffff
#define	__PRI_FAST16	__PRI_32
#else
#define	__PRI_FAST16	__PRI_64
#endif
#if INT_FAST32_MAX == 0x7fffffff
#define	__PRI_FAST32	__PRI_32
#else
#define	__PRI_FAST32	__PRI_64
#endif
#define	__PRI_FAST64	__PRI_64

#define	PRIb8		__PRI_8 "b"
#define	PRIb16		__PRI_16 "b"
#define	PRIb32		__PRI_32 "b"
#define	PRIb64		__PRI_64 "b"
#define	PRIbLEAST8	__PRI_8 "b"
#define	PRIbLEAST16	__PRI_16 "b"
#define	PRIbLEAST32	__PRI_32 "b"
#define	PRIbLEAST64	__PRI_64 "b"
#define	PRIbFAST8	__PRI_FAST8 "b"
#define	PRIbFAST16	__PRI_FAST16 "b"
#define	PRIbFAST32	__PRI_FAST32 "b"
#define	PRIbFAST64	__PRI_FAST64 "b"
#define	PRIbMAX		"j" "b"
#define	PRIbPTR		"t" "b"

#define	PRIB8		__PRI_8 "B"
#define	PRIB16		__PRI_16 "B"
#define	PRIB32		__PRI_32 "B"
#define	PRIB64		__PRI_64 "B"
#define	PRIBLEAST8	__PRI_8 "B"
#define	PRIBLEAST16	__PRI_16 "B"
#define	PRIBLEAST32	__PRI_32 "B"
#define	PRIBLEAST64	__PRI_64 "B"
#define	PRIBFAST8	__PRI_FAST8 "B"
#define	PRIBFAST16	__PRI_FAST16 "B"
#define	PRIBFAST32	__PRI_FAST32 "B"
#define	PRIBFAST64	__PRI_FAST64 "B"
#define	PRIBMAX		"j" "B"
#define	PRIBPTR		"t" "B"

#define	SCNb8		__PRI_8 "b"
#define	SCNb16		__PRI_16 "b"
#define	SCNb32		__PRI_32 "b"
#define	SCNb64		__PRI_64 "b"
#define	SCNbLEAST8	__PRI_8 "b"
#define	SCNbLEAST16	__PRI_16 "b"
#define	SCNbLEAST32	__PRI_32 "b"
#define	SCNbLEAST64	__PRI_64 "b"
#define	SCNbFAST8	__PRI_FAST8 "b"
#define	SCNbFAST16	__PRI_FAST16 "b"
#define	SCNbFAST32	__PRI_FAST32 "b"
#define	SCNbFAST64	__PRI_FAST64 "b"
#define	SCNbMAX		"j" "b"
#define	SCNbPTR		"t" "b"
#endif /* INT_FAST8_MAX */

#if defined(_BSD_WCHAR_T_) && !defined(__cplusplus)
typedef	_BSD_WCHAR_T_	wchar_t;
#undef	_BSD_WCHAR_T_
#endif

__BEGIN_DECLS
intmax_t	strtoimax(const char * __restrict,
		    char ** __restrict, int)
	    __ISOC23_RENAME(__isoc23_strtoimax);
uintmax_t	strtoumax(const char * __restrict,
		    char ** __restrict, int)
	    __ISOC23_RENAME(__isoc23_strtoumax);
intmax_t	wcstoimax(const wchar_t * __restrict,
		    wchar_t ** __restrict, int)
	    __ISOC23_RENAME(__isoc23_wcstoimax);
uintmax_t	wcstoumax(const wchar_t * __restrict,
		    wchar_t ** __restrict, int)
	    __ISOC23_RENAME(__isoc23_wcstoumax);

intmax_t	imaxabs(intmax_t);

typedef struct {
	intmax_t quot;
	intmax_t rem;
} imaxdiv_t;

imaxdiv_t	imaxdiv(intmax_t, intmax_t);

#if (_POSIX_C_SOURCE - 0) >= 200809L || defined(_NETBSD_SOURCE)
#  ifndef __LOCALE_T_DECLARED
typedef struct _locale		*locale_t;
#  define __LOCALE_T_DECLARED
#  endif
intmax_t	strtoimax_l(const char * __restrict,
		    char ** __restrict, int, locale_t)
	    __ISOC23_RENAME(__isoc23_strtoimax_l);
uintmax_t	strtoumax_l(const char * __restrict,
		    char ** __restrict, int, locale_t)
	    __ISOC23_RENAME(__isoc23_strtoumax_l);
intmax_t	wcstoimax_l(const wchar_t * __restrict,
		    wchar_t ** __restrict, int, locale_t)
	    __ISOC23_RENAME(__isoc23_wcstoimax_l);
uintmax_t	wcstoumax_l(const wchar_t * __restrict,
		    wchar_t ** __restrict, int, locale_t)
	    __ISOC23_RENAME(__isoc23_wcstoumax_l);
#endif


#if defined(_NETBSD_SOURCE)
intmax_t	strtoi(const char * __restrict, char ** __restrict, int,
	               intmax_t, intmax_t, int *)
	    __ISOC23_RENAME(__isoc23_strtoi);
uintmax_t	strtou(const char * __restrict, char ** __restrict, int,
	               uintmax_t, uintmax_t, int *)
	    __ISOC23_RENAME(__isoc23_strtou);

/* i18n variations */
intmax_t	strtoi_l(const char * __restrict, char ** __restrict, int,
	                 intmax_t, intmax_t, int *, locale_t)
	    __ISOC23_RENAME(__isoc23_strtoi_l);
uintmax_t	strtou_l(const char * __restrict, char ** __restrict, int,
	                 uintmax_t, uintmax_t, int *, locale_t)
	    __ISOC23_RENAME(__isoc23_strtou_l);
#endif /* defined(_NETBSD_SOURCE) */

__END_DECLS

#endif /* !_INTTYPES_H_ */
