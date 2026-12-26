/*	$NetBSD$	*/

/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright 2010 Nexenta Systems, Inc.  All rights reserved.
 * Copyright (c) 1995 Alex Tatmanjants <alex@elvisti.kiev.ua>
 *		at Electronni Visti IA, Kiev, Ukraine.
 *			All rights reserved.
 *
 * Copyright (c) 2011 The FreeBSD Foundation
 *
 * Portions of this software were developed by David Chisnall
 * under sponsorship from the FreeBSD Foundation.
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/*
 * LC_COLLATE tables, as localedef(1) writes them (FreeBSD's format).
 */

#ifndef _COLLATE_LOCAL_H_
#define	_COLLATE_LOCAL_H_

#include <sys/types.h>
#include <limits.h>
#include <stdint.h>
#include <wchar.h>

/* The file format has room for this many weights, whatever <limits.h> says. */
#define	COLLATE_WEIGHTS		10
#define	COLLATE_STR_LEN		24		/* should be 64-bit multiple */

#define	COLLATE_FMT_VERSION_LEN	12
#define	COLLATE_FMT_VERSION	"BSD 1.0\n"
#define	COLLATE_DEF_VERSION_LEN	12

#define	COLLATE_MAX_PRIORITY	(0x7fffffff)	/* max signed value */
#define	COLLATE_SUBST_PRIORITY	(0x40000000)	/* bit indicates subst table */

#define	DIRECTIVE_UNDEF		0x00
#define	DIRECTIVE_FORWARD	0x01
#define	DIRECTIVE_BACKWARD	0x02
#define	DIRECTIVE_POSITION	0x04
#define	DIRECTIVE_UNDEFINED	0x08	/* special last weight for UNDEFINED */

#define	DIRECTIVE_DIRECTION_MASK (DIRECTIVE_FORWARD | DIRECTIVE_BACKWARD)

/*
 * The collate file format is as follows:
 *
 * char	fmt_version[COLLATE_FMT_VERSION_LEN];	// must be COLLATE_FMT_VERSION
 * char	def_version[COLLATE_DEF_VERSION_LEN];	// NUL-terminated, may be empty
 * collate_info_t	info;			// see below, includes padding
 * collate_char_pri_t	char_data[256];		// 8 bit char values
 * collate_subst_t	subst[*];		// 0 or more substitutions
 * collate_chain_pri_t	chains[*];		// 0 or more chains
 * collate_large_pri_t	large[*];		// extended char priorities
 *
 * All structures are 32-bit aligned and in the byte order of the
 * machine the file is for; the file is mapped as it is.
 */

typedef struct collate_info {
	uint8_t directive_count;
	uint8_t directive[COLLATE_WEIGHTS];
	uint8_t chain_max_len; /* In padding */
	int32_t pri_count[COLLATE_WEIGHTS];
	int32_t flags;
	int32_t chain_count;
	int32_t large_count;
	int32_t subst_count[COLLATE_WEIGHTS];
	int32_t undef_pri[COLLATE_WEIGHTS];
} collate_info_t;

typedef struct collate_char {
	int32_t pri[COLLATE_WEIGHTS];
} collate_char_t;

typedef struct collate_chain {
	wchar_t str[COLLATE_STR_LEN];
	int32_t pri[COLLATE_WEIGHTS];
} collate_chain_t;

typedef struct collate_large {
	int32_t val;
	collate_char_t pri;
} collate_large_t;

typedef struct collate_subst {
	int32_t key;
	int32_t pri[COLLATE_STR_LEN];
} collate_subst_t;

/* A loaded LC_COLLATE: the part_impl of the category, NULL for C. */
typedef struct _CollateLocale {
	void			*map;
	size_t			maplen;
	const collate_info_t	*info;
	const collate_char_t	*char_pri_table;
	const collate_large_t	*large_pri_table;
	const collate_chain_t	*chain_pri_table;
	const collate_subst_t	*subst_table[COLLATE_WEIGHTS];
} _CollateLocale;

#define	_COLLATE_LOCALE(loc) \
    ((const _CollateLocale *)((loc)->part_impl[LC_COLLATE]))

/*
 * Pending weights of an expansion (a substitution): the next one and
 * the end of the table entry.
 */
typedef struct {
	const int32_t	*next;
	const int32_t	*end;
} _collate_state_t;

__BEGIN_DECLS
void	_collate_lookup(const _CollateLocale *, const wchar_t *, int *, int *,
	    int, _collate_state_t *);
size_t	_collate_wxfrm(const _CollateLocale *, const wchar_t *, wchar_t *,
	    size_t);
size_t	_collate_sxfrm(const _CollateLocale *, const wchar_t *, char *,
	    size_t);
int	_collate_wcscoll(const _CollateLocale *, const wchar_t *,
	    const wchar_t *);
const wchar_t *_collate_towcs(const char *, wchar_t *, size_t, wchar_t **,
	    locale_t);

/* Strings this long convert on the stack. */
#define	_COLLATE_WBUF	256
/* Bracket expressions: [.x.] and [=x=] in fnmatch(3) and regcomp(3). */
size_t	__collate_collating_symbol(wchar_t *, size_t, const char *, size_t,
	    mbstate_t *, locale_t);
int	__collate_equiv_class(const char *, size_t, mbstate_t *, locale_t);
int	__collate_equiv_value(locale_t, const wchar_t *, size_t);
size_t	__collate_equiv_match(int, wchar_t *, size_t, wchar_t, const char *,
	    size_t, mbstate_t *, size_t *, locale_t);
void	__collate_equiv_foreach(int, void (*)(wchar_t, void *), void *,
	    locale_t);
__END_DECLS

#endif /* !_COLLATE_LOCAL_H_ */
