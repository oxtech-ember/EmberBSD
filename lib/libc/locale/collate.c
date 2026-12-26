/*	$NetBSD$	*/

/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright 2014 Garrett D'Amore <garrett@damore.org>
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
 *
 * Adapted to xlocale by John Marino <draco@marino.st>
 *
 * Adapted to NetBSD's locale framework: the table is the LC_COLLATE
 * part of a locale (NULL for C), loaded through nb_lc_template.h, and
 * the lookups check table offsets they used to assume.
 */

#include "namespace.h"
#include "reentrant.h"
#include <sys/types.h>
#include <sys/queue.h>
#include <sys/stat.h>
#include <assert.h>
#include <errno.h>
#include <langinfo.h>
#include <limits.h>
#define __SETLOCALE_SOURCE__
#include <locale.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "setlocale_local.h"
#include "collate_local.h"

#include "citrus_namespace.h"
#include "citrus_bcs.h"
#include "citrus_region.h"
#include "citrus_lookup.h"
#include "citrus_aliasname_local.h"
#include "citrus_mmap.h"

__CTASSERT(sizeof(wchar_t) == sizeof(int32_t));
__CTASSERT(COLL_WEIGHTS_MAX == COLLATE_WEIGHTS);

#define _PREFIX(name)		__CONCAT(_bsd_LC_COLLATE_, name)
#define _CATEGORY_TYPE		_CollateLocale

#include "nb_lc_template_decl.h"

/*
 * Check a mapped LC_COLLATE file and point the table into it.
 */
static int
collate_init(_CollateLocale *table, void *map, size_t maplen)
{
	const char *p = map;
	const collate_info_t *info;
	size_t need, n;
	int z, i;

	if (maplen < COLLATE_FMT_VERSION_LEN + COLLATE_DEF_VERSION_LEN +
	    sizeof(*info))
		return EFTYPE;
	if (strncmp(p, COLLATE_FMT_VERSION, COLLATE_FMT_VERSION_LEN) != 0)
		return EFTYPE;
	p += COLLATE_FMT_VERSION_LEN + COLLATE_DEF_VERSION_LEN;
	info = (const void *)p;
	p += sizeof(*info);
	maplen -= (size_t)(p - (const char *)map);

	/* The pass after the last directive is the UNDEFINED pass. */
	if (info->directive_count < 1 ||
	    info->directive_count >= COLLATE_WEIGHTS ||
	    info->chain_count < 0 || info->large_count < 0 ||
	    info->chain_max_len > COLLATE_STR_LEN)
		return EFTYPE;

	need = sizeof(collate_char_t) * (UCHAR_MAX + 1);
	n = (size_t)info->chain_count;
	if (n > maplen / sizeof(collate_chain_t))
		return EFTYPE;
	need += n * sizeof(collate_chain_t);
	n = (size_t)info->large_count;
	if (n > maplen / sizeof(collate_large_t))
		return EFTYPE;
	need += n * sizeof(collate_large_t);
	for (z = 0; z < info->directive_count; z++) {
		if (info->subst_count[z] < 0)
			return EFTYPE;
		n = (size_t)info->subst_count[z];
		if (n > maplen / sizeof(collate_subst_t))
			return EFTYPE;
		need += n * sizeof(collate_subst_t);
	}
	if (need != maplen)
		return EFTYPE;

	table->map = map;
	table->info = info;
	table->char_pri_table = (const void *)p;
	p += sizeof(collate_char_t) * (UCHAR_MAX + 1);
	for (z = 0; z < COLLATE_WEIGHTS; z++)
		table->subst_table[z] = NULL;
	for (z = 0; z < info->directive_count; z++) {
		if (info->subst_count[z] == 0)
			continue;
		table->subst_table[z] = (const void *)p;
		/* An expansion is found by its index, kept in its key. */
		for (i = 0; i < info->subst_count[z]; i++)
			if (table->subst_table[z][i].key !=
			    (i | COLLATE_SUBST_PRIORITY))
				return EFTYPE;
		p += (size_t)info->subst_count[z] * sizeof(collate_subst_t);
	}
	table->chain_pri_table = info->chain_count > 0 ? (const void *)p :
	    NULL;
	p += (size_t)info->chain_count * sizeof(collate_chain_t);
	table->large_pri_table = info->large_count > 0 ? (const void *)p :
	    NULL;
	return 0;
}

static int
_PREFIX(create_impl)(const char * __restrict root,
    const char * __restrict name, _CollateLocale ** __restrict pdata)
{
	char path[PATH_MAX + 1];
	struct _region r;
	struct stat st;
	_CollateLocale *table;
	int ret;

	_DIAGASSERT(root != NULL);
	_DIAGASSERT(name != NULL);
	_DIAGASSERT(pdata != NULL);

	snprintf(path, sizeof(path), "%s/%s/LC_COLLATE", root, name);
	ret = _citrus_map_file(&r, path);
	if (ret == ENOENT) {
		/*
		 * A locale without collation data (a stateful encoding,
		 * or one no collation was made for) collates as C.
		 */
		snprintf(path, sizeof(path), "%s/%s/LC_CTYPE", root, name);
		if (stat(path, &st) == 0) {
			*pdata = NULL;
			return 0;
		}
		return ENOENT;
	}
	if (ret)
		return ret;
	table = malloc(sizeof(*table));
	if (table == NULL) {
		_citrus_unmap_file(&r);
		return ENOMEM;
	}
	table->maplen = _region_size(&r);
	ret = collate_init(table, _region_head(&r), table->maplen);
	if (ret) {
		free(table);
		_citrus_unmap_file(&r);
		return ret;
	}
	*pdata = table;
	return 0;
}

static __inline void
_PREFIX(update_global)(_CollateLocale *data)
{

	/* Nothing is cached outside the locale. */
	(void)data;
}

#define _CATEGORY_ID		LC_COLLATE
#define _CATEGORY_NAME		"LC_COLLATE"

#include "nb_lc_template.h"

static const collate_subst_t *
substsearch(const _CollateLocale *table, int32_t key, int pass)
{
	int32_t i;

	if (pass >= table->info->directive_count)
		return NULL;
	if (key < 0 || !(key & COLLATE_SUBST_PRIORITY))
		return NULL;
	i = key & ~COLLATE_SUBST_PRIORITY;
	if (i >= table->info->subst_count[pass])
		return NULL;
	return &table->subst_table[pass][i];
}

static const collate_chain_t *
chainsearch(const _CollateLocale *table, const wchar_t *key, int *len)
{
	int low = 0;
	int high = table->info->chain_count - 1;
	int next, compar, l;
	const collate_chain_t *p;
	const collate_chain_t *tab = table->chain_pri_table;

	if (high < 0)
		return NULL;

	while (low <= high) {
		next = (low + high) / 2;
		p = tab + next;
		compar = *key - *p->str;
		if (compar == 0) {
			l = (int)wcsnlen(p->str, COLLATE_STR_LEN);
			compar = wcsncmp(key, p->str, (size_t)l);
			if (compar == 0) {
				*len = l;
				return p;
			}
		}
		if (compar > 0)
			low = next + 1;
		else
			high = next - 1;
	}
	return NULL;
}

static const collate_large_t *
largesearch(const _CollateLocale *table, const wchar_t key)
{
	int low = 0;
	int high = table->info->large_count - 1;
	int next;
	const collate_large_t *p;
	const collate_large_t *tab = table->large_pri_table;

	if (high < 0)
		return NULL;

	while (low <= high) {
		next = (low + high) / 2;
		p = tab + next;
		if (key == p->val)
			return p;
		if (key > p->val)
			low = next + 1;
		else
			high = next - 1;
	}
	return NULL;
}

/*
 * The weight at level `which' of the collating element at t: *len is
 * the number of characters it takes (0 while an expansion is being
 * consumed from *state).
 */
void
_collate_lookup(const _CollateLocale *table, const wchar_t *t, int *len,
    int *pri, int which, _collate_state_t *state)
{
	const collate_chain_t *p2;
	const collate_large_t *match;
	const collate_subst_t *sp;
	int p, l;

	/*
	 * If this is the "last" pass for the UNDEFINED, then
	 * we just return the priority itself.
	 */
	if (which >= table->info->directive_count) {
		*pri = *t;
		*len = 1;
		state->next = NULL;
		return;
	}

	/*
	 * If we have remaining substitution data from a previous
	 * call, consume it first.  A zero weight ends the expansion.
	 */
	if (state->next != NULL) {
		*pri = *state->next++;
		if (state->next == state->end || *state->next == 0)
			state->next = NULL;
		*len = 0;
		return;
	}

	/* No active substitutions */
	*len = 1;

	/*
	 * Check for composites such as diphthongs that collate as a
	 * single element (aka chains or collating-elements).
	 */
	if (((p2 = chainsearch(table, t, &l)) != NULL) &&
	    ((p = p2->pri[which]) >= 0)) {

		*len = l;
		*pri = p;

	} else if (*t >= 0 && *t <= UCHAR_MAX) {

		/*
		 * Character is a small (8-bit) character.
		 * We just look these up directly for speed.
		 */
		*pri = table->char_pri_table[*t].pri[which];

	} else if ((table->info->large_count > 0) &&
	    ((match = largesearch(table, *t)) != NULL)) {

		/*
		 * Character was found in the extended table.
		 */
		*pri = match->pri.pri[which];

	} else {
		/*
		 * Character lacks a specific definition.
		 */
		if (table->info->directive[which] & DIRECTIVE_UNDEFINED) {
			/* Mask off sign bit to prevent ordering confusion. */
			*pri = (*t & COLLATE_MAX_PRIORITY);
		} else {
			*pri = table->info->undef_pri[which];
		}
		/* No substitutions for undefined characters! */
		return;
	}

	/*
	 * Try substituting (expanding) the character.  We are
	 * currently doing this *after* the chain compression.  I
	 * think it should not matter, but this way might be slightly
	 * faster.
	 *
	 * We do this after the priority search, as this will help us
	 * to identify a single key value.  In order for this to work,
	 * its important that the priority assigned to a given element
	 * to be substituted be unique for that level.  The localedef
	 * code ensures this for us.
	 */
	if ((sp = substsearch(table, *pri, which)) != NULL) {
		if ((*pri = sp->pri[0]) > 0 && sp->pri[1] != 0) {
			state->next = &sp->pri[1];
			state->end = &sp->pri[COLLATE_STR_LEN];
		}
	}
}

/*
 * The string reversed, for a backward pass: in buf if it fits, else
 * in *alloc.
 */
static const wchar_t *
reversed(const wchar_t *s, wchar_t *buf, size_t buflen, wchar_t **alloc)
{
	size_t n = wcslen(s), i;
	wchar_t *r;

	if (n < buflen)
		r = buf;
	else {
		free(*alloc);
		if ((*alloc = malloc((n + 1) * sizeof(*r))) == NULL)
			return NULL;
		r = *alloc;
	}
	for (i = 0; i < n; i++)
		r[i] = s[n - 1 - i];
	r[n] = 0;
	return r;
}

#define	REVBUF	64

/*
 * This is the meaty part of wcsxfrm & strxfrm.  Note that it does
 * NOT NULL terminate.  That is left to the caller.
 */
size_t
_collate_wxfrm(const _CollateLocale *table, const wchar_t *src, wchar_t *xf,
    size_t room)
{
	int		pri;
	int		len;
	const wchar_t	*t;
	wchar_t		*tr = NULL, rbuf[REVBUF];
	int		direc;
	int		pass;
	_collate_state_t state;
	size_t		want = 0;
	size_t		need = 0;
	int		ndir = table->info->directive_count;

	_DIAGASSERT(src != NULL);

	for (pass = 0; pass <= ndir; pass++) {

		state.next = NULL;

		if (pass != 0) {
			/* insert level separator from the previous pass */
			if (room) {
				*xf++ = 1;
				room--;
			}
			want++;
		}

		/* special pass for undefined */
		if (pass == ndir) {
			direc = DIRECTIVE_FORWARD | DIRECTIVE_UNDEFINED;
		} else {
			direc = table->info->directive[pass];
		}

		t = src;

		if (direc & DIRECTIVE_BACKWARD) {
			if ((t = reversed(src, rbuf, REVBUF, &tr)) == NULL) {
				errno = ENOMEM;
				goto fail;
			}
		}

		while (*t || state.next) {
			_collate_lookup(table, t, &len, &pri, pass, &state);
			t += len;
			if (pri <= 0) {
				if (pri < 0) {
					errno = EINVAL;
					goto fail;
				}
				state.next = NULL;
				if (!(direc & DIRECTIVE_POSITION))
					continue;
				pri = COLLATE_MAX_PRIORITY;
			}
			if (room) {
				*xf++ = pri;
				room--;
			}
			want++;
			need = want;
		}
	}
	free(tr);
	return need;

fail:
	free(tr);
	return (size_t)-1;
}

/*
 * In the non-POSIX case, we transform each character into a string of
 * characters representing the character's priority.  Since char is usually
 * signed, we are limited by 7 bits per byte.  To avoid zero, we need to add
 * XFRM_OFFSET, so we can't use a full 7 bits.  For simplicity, we choose 6
 * bits per byte.
 *
 * It turns out that we sometimes have real priorities that are
 * 31-bits wide.  (But: be careful using priorities where the high
 * order bit is set -- i.e. the priority is negative.  The sort order
 * may be surprising!)
 */
#define	XFRM_BYTES	6
#define	XFRM_OFFSET	('0')	/* make all printable characters */
#define	XFRM_SHIFT	6
#define	XFRM_MASK	((1 << XFRM_SHIFT) - 1)
#define	XFRM_SEP	('.')	/* chosen to be less than XFRM_OFFSET */

static int
xfrm(const _CollateLocale *table, unsigned char *p, int pri, int pass)
{
	/* we use unsigned to ensure zero fill on right shift */
	uint32_t val = (uint32_t)table->info->pri_count[pass];
	int nc = 0;

	while (val) {
		*p = (pri & XFRM_MASK) + XFRM_OFFSET;
		pri >>= XFRM_SHIFT;
		val >>= XFRM_SHIFT;
		p++;
		nc++;
	}
	return nc;
}

size_t
_collate_sxfrm(const _CollateLocale *table, const wchar_t *src, char *xf,
    size_t room)
{
	int		pri;
	int		len;
	const wchar_t	*t;
	wchar_t		*tr = NULL, rbuf[REVBUF];
	int		direc;
	int		pass;
	_collate_state_t state;
	size_t		want = 0;
	size_t		need = 0;
	int		b;
	uint8_t		buf[XFRM_BYTES];
	int		ndir = table->info->directive_count;

	_DIAGASSERT(src != NULL);

	for (pass = 0; pass <= ndir; pass++) {

		state.next = NULL;

		if (pass != 0) {
			/* insert level separator from the previous pass */
			if (room) {
				*xf++ = XFRM_SEP;
				room--;
			}
			want++;
		}

		/* special pass for undefined */
		if (pass == ndir) {
			direc = DIRECTIVE_FORWARD | DIRECTIVE_UNDEFINED;
		} else {
			direc = table->info->directive[pass];
		}

		t = src;

		if (direc & DIRECTIVE_BACKWARD) {
			if ((t = reversed(src, rbuf, REVBUF, &tr)) == NULL) {
				errno = ENOMEM;
				goto fail;
			}
		}

		while (*t || state.next) {
			_collate_lookup(table, t, &len, &pri, pass, &state);
			t += len;
			if (pri <= 0) {
				if (pri < 0) {
					errno = EINVAL;
					goto fail;
				}
				state.next = NULL;
				if (!(direc & DIRECTIVE_POSITION))
					continue;
				pri = COLLATE_MAX_PRIORITY;
			}

			b = xfrm(table, buf, pri, pass);
			want += (size_t)b;
			while (b) {
				b--;
				if (room) {
					*xf++ = (char)buf[b];
					room--;
				}
			}
			need = want;
		}
	}
	free(tr);
	return need;

fail:
	free(tr);
	return (size_t)-1;
}

/*
 * Compare two wide strings level by level.  Each level must be run in
 * full: a level can ignore a character that another does not.  The
 * pass after the last level orders by the UNDEFINED weights.
 */
int
_collate_wcscoll(const _CollateLocale *table, const wchar_t *ws1,
    const wchar_t *ws2)
{
	int len1, len2, pri1, pri2;
	wchar_t *tr1 = NULL, *tr2 = NULL, rbuf1[REVBUF], rbuf2[REVBUF];
	int direc, pass;
	int ret = wcscmp(ws1, ws2);

	if (ret == 0)
		return 0;
	if (*ws1 == 0 && *ws2 != 0)
		return -1;
	if (*ws1 != 0 && *ws2 == 0)
		return 1;

	for (pass = 0; pass <= table->info->directive_count; pass++) {

		_collate_state_t st1 = { NULL, NULL };
		_collate_state_t st2 = { NULL, NULL };
		const wchar_t	*w1 = ws1;
		const wchar_t	*w2 = ws2;

		/* special pass for UNDEFINED */
		if (pass == table->info->directive_count) {
			direc = DIRECTIVE_FORWARD;
		} else {
			direc = table->info->directive[pass];
		}

		if (direc & DIRECTIVE_BACKWARD) {
			if ((w1 = reversed(ws1, rbuf1, REVBUF, &tr1)) == NULL ||
			    (w2 = reversed(ws2, rbuf2, REVBUF, &tr2)) == NULL)
				goto end;
		}

		if (direc & DIRECTIVE_POSITION) {
			int check1, check2;
			while (*w1 && *w2) {
				pri1 = pri2 = 0;
				check1 = check2 = 1;
				while ((pri1 == pri2) && (check1 || check2)) {
					if (check1) {
						_collate_lookup(table, w1, &len1,
						    &pri1, pass, &st1);
						if (pri1 < 0) {
							errno = EINVAL;
							goto end;
						}
						if (!pri1) {
							pri1 = COLLATE_MAX_PRIORITY;
							st1.next = NULL;
						}
						check1 = (st1.next != NULL);
					}
					if (check2) {
						_collate_lookup(table, w2, &len2,
						    &pri2, pass, &st2);
						if (pri2 < 0) {
							errno = EINVAL;
							goto end;
						}
						if (!pri2) {
							pri2 = COLLATE_MAX_PRIORITY;
							st2.next = NULL;
						}
						check2 = (st2.next != NULL);
					}
				}
				if (pri1 != pri2) {
					ret = pri1 < pri2 ? -1 : 1;
					goto end;
				}
				w1 += len1;
				w2 += len2;
			}
			if (!*w1) {
				if (*w2) {
					ret = -1;
					goto end;
				}
			} else {
				ret = 1;
				goto end;
			}
		} else {
			int vpri1 = 0, vpri2 = 0;
			while (*w1 || *w2 || st1.next || st2.next) {
				pri1 = 1;
				while (*w1 || st1.next) {
					_collate_lookup(table, w1, &len1, &pri1,
					    pass, &st1);
					w1 += len1;
					if (pri1 > 0) {
						vpri1++;
						break;
					}

					if (pri1 < 0) {
						errno = EINVAL;
						goto end;
					}
					st1.next = NULL;
				}
				pri2 = 1;
				while (*w2 || st2.next) {
					_collate_lookup(table, w2, &len2, &pri2,
					    pass, &st2);
					w2 += len2;
					if (pri2 > 0) {
						vpri2++;
						break;
					}
					if (pri2 < 0) {
						errno = EINVAL;
						goto end;
					}
					st2.next = NULL;
				}
				if ((!pri1 || !pri2) && (vpri1 == vpri2))
					break;
				if (pri1 != pri2) {
					ret = pri1 < pri2 ? -1 : 1;
					goto end;
				}
			}
			if (vpri1 && !vpri2) {
				ret = 1;
				goto end;
			}
			if (!vpri1 && vpri2) {
				ret = -1;
				goto end;
			}
		}
	}
	ret = 0;

end:
	free(tr1);
	free(tr2);

	return ret;
}

/*
 * s as a wide string, in buf if it fits, else in *alloc; NULL with
 * errno set if s is not a valid string in the locale's encoding.  A
 * multibyte string never has more characters than bytes.
 */
const wchar_t *
_collate_towcs(const char *s, wchar_t *buf, size_t buflen, wchar_t **alloc,
    locale_t loc)
{
	size_t n = strlen(s) + 1;
	mbstate_t mbs;
	wchar_t *w;

	if (n <= buflen)
		w = buf;
	else {
		if ((w = malloc(n * sizeof(*w))) == NULL)
			return NULL;
		*alloc = w;
	}
	memset(&mbs, 0, sizeof(mbs));
	if (mbsrtowcs_l(w, &s, n, &mbs, loc) == (size_t)-1)
		return NULL;
	return w;
}

/*
 * Equivalence classes and collating symbols for bracket expressions.
 * A class is one more than the primary weight of a collating element,
 * so that elements the locale ignores at the primary level (weight 0)
 * form a class of their own, distinct from every real weight, and 0
 * means the element is not in the locale's tables.  A primary weight is
 * either the ordinal number localedef gives a table entry or, for an
 * element that expands to a sequence of weights, a substitution key
 * (bit 30 set) shared by every element with the same expansion, so that
 * those elements form one class; both are below INT_MAX.  In a locale
 * without collation data every character is its own class.
 */

/* The primary weight of the single character wc, or -1. */
static int32_t
char_primary(const _CollateLocale *table, wchar_t wc)
{
	const collate_large_t *match;

	if (wc >= 0 && wc <= UCHAR_MAX)
		return table->char_pri_table[wc].pri[0];
	if (table->info->large_count > 0 &&
	    (match = largesearch(table, wc)) != NULL)
		return match->pri.pri[0];
	return -1;
}

static int
weight_class(int32_t e)
{

	if (e < 0 || e >= INT_MAX)
		return 0;
	return (int)e + 1;
}

/* The primary weight of the elements in class ec (ec > 0). */
static int32_t
class_weight(int ec)
{

	return (int32_t)ec - 1;
}

/* The equivalence class of the collating element str[0..len). */
int
__collate_equiv_value(locale_t loc, const wchar_t *str, size_t len)
{
	const _CollateLocale *table = _COLLATE_LOCALE(loc);
	const collate_chain_t *match;
	wchar_t name[COLLATE_STR_LEN];
	int clen;

	if (len < 1 || len >= COLLATE_STR_LEN)
		return -1;
	if (table == NULL)
		return (len == 1 && *str >= 0 && *str <= UCHAR_MAX) ?
		    (int)*str : -1;
	if (len == 1)
		return weight_class(char_primary(table, *str));
	if (table->info->chain_count > 0) {
		wcsncpy(name, str, len);
		name[len] = L'\0';
		match = chainsearch(table, name, &clen);
		if (match != NULL && (size_t)clen == len)
			return weight_class(match->pri[0] < 0 ?
			    -match->pri[0] : match->pri[0]);
	}
	return 0;
}

/* src[0..slen) as wide characters in wname; their count, or -1. */
static ssize_t
symbol_towcs(wchar_t *wname, const char *src, size_t slen, mbstate_t *ps,
    locale_t loc)
{
	size_t len, l;
	wchar_t w;

	for (len = 0; slen > 0; len++) {
		l = mbrtowc_l(&w, src, slen, ps, loc);
		if (l == (size_t)-1 || l == (size_t)-2)
			return -1;
		if (l == 0)
			break;
		if (len >= COLLATE_STR_LEN - 1)
			return -1;
		wname[len] = w;
		src += l;
		slen -= l;
	}
	wname[len] = L'\0';
	return (ssize_t)len;
}

/*
 * The collating symbol named by src[0..slen) (the inside of [.x.]):
 * its characters in dst, and their count; 0 if the locale has no such
 * collating element, (size_t)-1 on an invalid name or a short dst.
 */
size_t
__collate_collating_symbol(wchar_t *dst, size_t dlen, const char *src,
    size_t slen, mbstate_t *ps, locale_t loc)
{
	const _CollateLocale *table = _COLLATE_LOCALE(loc);
	const collate_chain_t *match;
	wchar_t wname[COLLATE_STR_LEN];
	ssize_t len;
	int clen;

	if ((len = symbol_towcs(wname, src, slen, ps, loc)) <= 0 ||
	    (size_t)len > dlen)
		return (size_t)-1;
	if (len == 1) {
		/* every character of the codeset is a collating element */
		*dst = *wname;
		return 1;
	}
	if (table == NULL || table->info->chain_count == 0)
		return 0;
	match = chainsearch(table, wname, &clen);
	if (match == NULL || clen != len)
		return 0;
	wcsncpy(dst, wname, (size_t)len);
	return (size_t)len;
}

/*
 * The equivalence class named by src[0..slen) (the inside of [=x=]):
 * 0 if the name is a collating element without collation data, so it
 * stands for itself; -1 if it is not a collating element.
 */
int
__collate_equiv_class(const char *src, size_t slen, mbstate_t *ps,
    locale_t loc)
{
	const _CollateLocale *table = _COLLATE_LOCALE(loc);
	wchar_t wname[COLLATE_STR_LEN];
	ssize_t len;

	if ((len = symbol_towcs(wname, src, slen, ps, loc)) <= 0)
		return -1;
	if (table == NULL)
		return len == 1 ? 0 : -1;
	return __collate_equiv_value(loc, wname, (size_t)len);
}

/*
 * Whether the collating element at the start of the string, start
 * followed by src[0..slen), is in class equiv_class: the number of
 * wide characters it takes (0 if it is not in the class), with the
 * bytes of src it takes in *rlen and its characters in dst.
 * (size_t)-1 if dst is too short or the locale has no collation data.
 */
size_t
__collate_equiv_match(int equiv_class, wchar_t *dst, size_t dlen,
    wchar_t start, const char *src, size_t slen, mbstate_t *ps,
    size_t *rlen, locale_t loc)
{
	const _CollateLocale *table = _COLLATE_LOCALE(loc);
	const collate_chain_t *ch;
	wchar_t buf[COLLATE_STR_LEN], w;
	size_t len, l, used, bytes[COLLATE_STR_LEN];
	mbstate_t save, local;
	int clen, want;

	if (table == NULL)
		return (size_t)-1;
	if (equiv_class <= 0)
		return 0;
	want = class_weight(equiv_class);
	if (ps == NULL) {
		memset(&local, 0, sizeof(local));
		ps = &local;
	}
	save = *ps;
	len = 0;
	bytes[0] = 0;
	if (start != L'\0')
		buf[len++] = start;
	/* read up to the longest contraction, minding the bytes taken */
	used = 0;
	while (slen > used && len < (size_t)table->info->chain_max_len &&
	    len < COLLATE_STR_LEN - 1) {
		l = mbrtowc_l(&w, src + used, slen - used, ps, loc);
		if (l == (size_t)-1 || l == (size_t)-2 || l == 0)
			break;
		used += l;
		bytes[len] = used;
		buf[len++] = w;
	}
	buf[len] = L'\0';
	*ps = save;
	if (len == 0)
		return 0;

	clen = 0;
	if (len > 1 && table->info->chain_count > 0 &&
	    (ch = chainsearch(table, buf, &clen)) != NULL &&
	    (ch->pri[0] < 0 ? -ch->pri[0] : ch->pri[0]) == want)
		;
	else if (char_primary(table, buf[0]) == want)
		clen = 1;
	else
		return 0;

	if (dst != NULL) {
		if (dlen < (size_t)clen)
			return (size_t)-1;
		wmemcpy(dst, buf, (size_t)clen);
	}
	/* bytes of src the element takes (start came from elsewhere) */
	l = (size_t)clen - (start != L'\0' ? 1 : 0);
	used = l == 0 ? 0 : bytes[start != L'\0' ? l : l - 1];
	/* leave *ps as after those bytes */
	while (l-- > 0) {
		size_t n = mbrtowc_l(&w, src, slen, ps, loc);

		src += n;
		slen -= n;
	}
	if (rlen != NULL)
		*rlen = used;
	return (size_t)clen;
}

/* Call fn for every single character in equivalence class ec. */
void
__collate_equiv_foreach(int ec, void (*fn)(wchar_t, void *), void *arg,
    locale_t loc)
{
	const _CollateLocale *table = _COLLATE_LOCALE(loc);
	const collate_large_t *p;
	int32_t want;
	int i;

	if (table == NULL) {
		if (ec >= 0 && ec <= UCHAR_MAX)
			fn((wchar_t)ec, arg);
		return;
	}
	if (ec <= 0)
		return;
	want = class_weight(ec);
	for (i = 0; i <= UCHAR_MAX; i++)
		if (table->char_pri_table[i].pri[0] == want)
			fn((wchar_t)i, arg);
	for (i = 0, p = table->large_pri_table;
	    i < table->info->large_count; i++, p++)
		if (p->pri.pri[0] == want)
			fn(p->val, arg);
}
