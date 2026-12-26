/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/*
 * LC_COLLATE: orders that differ from byte order, in UTF-8 and legacy
 * locales, and agreement between strcoll, strxfrm, wcscoll, wcsxfrm,
 * and their explicit-locale variants.
 */

#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <atf-c.h>

struct order {
	const char *locale;
	const char *words[12];		/* strictly increasing */
};

static const struct order orders[] = {
	/* case and accents are tertiary and secondary differences */
	{ "en_US.UTF-8", { "a", "A", "b", "B", NULL } },
	{ "en_US.UTF-8", { "cote", "cot\xc3\xa9", "c\xc3\xb4te",
	    "c\xc3\xb4t\xc3\xa9", NULL } },
	{ "en_US.UTF-8", { "\xc3\xa5ngest", "zebra", NULL } },
	{ "de_DE.UTF-8", { "Arg", "\xc3\x84rgerlich", "Arm", "Assistent",
	    "A\xc3\x9flar", "Assoziation", NULL } },
	{ "sv_SE.UTF-8", { "zebra", "\xc3\xa5ngest", "\xc3\xa4rlig",
	    "\xc3\xb6rn", NULL } },
	{ "da_DK.UTF-8", { "zebra", "\xc3\xa6" "ble", "\xc3\xb8re",
	    "\xc3\xa5r", NULL } },
	{ "cs_CZ.UTF-8", { "hrad", "chata", "ivan", NULL } },
	{ "cs_CZ.UTF-8", { "cvik", "\xc4\x8d" "as", "dub", NULL } },
	{ "sk_SK.UTF-8", { "baa", "ba\xc3\xa1", "b\xc3\xa1" "a", "bab",
	    "b\xc3\xa1" "b", "bac", "b\xc3\xa1" "c", "ba\xc4\x8d", NULL } },
	{ "es_ES.UTF-8", { "chispa", "cinco", "nube", "\xc3\xb1" "and\xc3\xba",
	    "oso", NULL } },
	{ "pl_PL.UTF-8", { "lato", "\xc5\x82\xc3\xb3" "d\xc5\xba", "mama",
	    NULL } },
	{ "tr_TR.UTF-8", { "cam", "\xc3\xa7" "am", "dam", NULL } },
	{ "tr_TR.UTF-8", { "\xc4\xb1l\xc4\xb1k", "iyi", NULL } },
	{ "ru_RU.UTF-8", { "\xd0\xb5\xd0\xb4\xd0\xbe\xd0\xba",
	    "\xd1\x91\xd0\xb6",
	    "\xd0\xb5\xd0\xb7\xd0\xb4\xd0\xb8\xd1\x82\xd1\x8c", NULL } },
	/* legacy encodings */
	{ "de_DE.ISO8859-1", { "Arg", "\xc4rgerlich", "Arm", NULL } },
	{ "sv_SE.ISO8859-15", { "zebra", "\xe5ngest", "\xe4rlig", "\xf6rn",
	    NULL } },
	{ "ru_RU.KOI8-R", { "\xc5\xc4\xcf\xcb", "\xa3\xd6",
	    "\xc5\xda\xc4\xc9\xd4\xd8", NULL } },
	{ "ja_JP.eucJP", { "\xa4\xa2", "\xa4\xa4", "\xa4\xa6", NULL } },
	{ "ko_KR.eucKR", { "\xb0\xa1", "\xb3\xaa", "\xb4\xd9", NULL } },
	{ NULL, { NULL } }
};

static int
sign(int v)
{

	return (v > 0) - (v < 0);
}

static char *
xfrm(const char *s)
{
	size_t n, m;
	char *buf, small[1];

	n = strxfrm(NULL, s, 0);
	/* a short buffer still reports the full length */
	ATF_CHECK_EQ(strxfrm(small, s, sizeof(small)), n);
	buf = malloc(n + 1);
	ATF_REQUIRE(buf != NULL);
	m = strxfrm(buf, s, n + 1);
	ATF_CHECK_EQ(m, n);
	ATF_CHECK_EQ(strlen(buf), n);
	return buf;
}

static wchar_t *
widen(const char *s)
{
	size_t n;
	wchar_t *w;

	n = mbstowcs(NULL, s, 0);
	ATF_REQUIRE_MSG(n != (size_t)-1, "mbstowcs: %s", strerror(errno));
	w = calloc(n + 1, sizeof(*w));
	ATF_REQUIRE(w != NULL);
	ATF_REQUIRE_EQ(mbstowcs(w, s, n + 1), n);
	return w;
}

static wchar_t *
wxfrm(const wchar_t *s)
{
	size_t n;
	wchar_t *buf;

	n = wcsxfrm(NULL, s, 0);
	buf = calloc(n + 1, sizeof(*buf));
	ATF_REQUIRE(buf != NULL);
	ATF_CHECK_EQ(wcsxfrm(buf, s, n + 1), n);
	ATF_CHECK_EQ(wcslen(buf), n);
	return buf;
}

/* Every interface agrees with the expected order, both ways round. */
static void
check_pair(const char *loc, const char *a, const char *b, locale_t l)
{
	char *xa, *xb;
	wchar_t *wa, *wb, *wxa, *wxb;

	ATF_CHECK_MSG(strcoll(a, b) < 0, "%s: strcoll(%s, %s) = %d",
	    loc, a, b, strcoll(a, b));
	ATF_CHECK_MSG(strcoll(b, a) > 0, "%s: strcoll(%s, %s) = %d",
	    loc, b, a, strcoll(b, a));
	ATF_CHECK_EQ(strcoll(a, a), 0);
	ATF_CHECK_MSG(strcoll_l(a, b, l) < 0, "%s: strcoll_l(%s, %s)",
	    loc, a, b);

	xa = xfrm(a);
	xb = xfrm(b);
	ATF_CHECK_MSG(strcmp(xa, xb) < 0, "%s: strxfrm(%s) >= strxfrm(%s)",
	    loc, a, b);
	free(xa);
	free(xb);

	wa = widen(a);
	wb = widen(b);
	ATF_CHECK_MSG(wcscoll(wa, wb) < 0, "%s: wcscoll(%s, %s)", loc, a, b);
	ATF_CHECK_MSG(wcscoll(wb, wa) > 0, "%s: wcscoll(%s, %s)", loc, b, a);
	ATF_CHECK_MSG(wcscoll_l(wa, wb, l) < 0, "%s: wcscoll_l(%s, %s)",
	    loc, a, b);
	wxa = wxfrm(wa);
	wxb = wxfrm(wb);
	ATF_CHECK_MSG(wcscmp(wxa, wxb) < 0, "%s: wcsxfrm(%s) >= wcsxfrm(%s)",
	    loc, a, b);
	free(wxa);
	free(wxb);
	free(wa);
	free(wb);
}

ATF_TC(orders);
ATF_TC_HEAD(orders, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Collation orders of several locales, through every interface");
}
ATF_TC_BODY(orders, tc)
{
	const struct order *o;
	const char * const *a, * const *b;
	locale_t l;

	for (o = orders; o->locale != NULL; o++) {
		ATF_REQUIRE_MSG(setlocale(LC_ALL, o->locale) != NULL,
		    "no locale %s", o->locale);
		l = newlocale(LC_ALL_MASK, o->locale, (locale_t)0);
		ATF_REQUIRE(l != (locale_t)0);
		for (a = o->words; *a != NULL; a++)
			for (b = a + 1; *b != NULL; b++)
				check_pair(o->locale, *a, *b, l);
		freelocale(l);
	}
}

ATF_TC(c_locale);
ATF_TC_HEAD(c_locale, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "The C and POSIX locales collate in byte order, so the orders "
	    "above are not met by byte comparison");
}
ATF_TC_BODY(c_locale, tc)
{
	static const char *s[] = { "a", "B", "\xc3\xa5", "z", "\xff" };
	size_t i, j;
	char buf[8];

	ATF_REQUIRE(setlocale(LC_ALL, "C") != NULL);
	for (i = 0; i < __arraycount(s); i++)
		for (j = 0; j < __arraycount(s); j++)
			ATF_CHECK_EQ(sign(strcoll(s[i], s[j])),
			    sign(strcmp(s[i], s[j])));
	ATF_CHECK_EQ(strxfrm(buf, "abc", sizeof(buf)), 3);
	ATF_CHECK_STREQ(buf, "abc");

	/* byte order disagrees with en_US.UTF-8 for these */
	ATF_CHECK(strcoll("B", "a") < 0);
	ATF_CHECK(strcoll("z", "\xc3\xa5") < 0);
	ATF_REQUIRE(setlocale(LC_COLLATE, "en_US.UTF-8") != NULL);
	ATF_REQUIRE(setlocale(LC_CTYPE, "en_US.UTF-8") != NULL);
	ATF_CHECK(strcoll("B", "a") > 0);
	ATF_CHECK(strcoll("z", "\xc3\xa5") > 0);
	ATF_REQUIRE(setlocale(LC_COLLATE, "POSIX") != NULL);
	ATF_CHECK(strcoll("B", "a") < 0);
}

ATF_TC(explicit_locale);
ATF_TC_HEAD(explicit_locale, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "Explicit locale objects keep their order across setlocale calls");
}
ATF_TC_BODY(explicit_locale, tc)
{
	locale_t sv, en;
	const char *ae = "\xc3\xa4rlig";

	ATF_REQUIRE(setlocale(LC_ALL, "en_US.UTF-8") != NULL);
	ATF_CHECK(strcoll(ae, "zebra") < 0);
	sv = newlocale(LC_ALL_MASK, "sv_SE.UTF-8", (locale_t)0);
	ATF_REQUIRE(sv != (locale_t)0);
	en = duplocale(LC_GLOBAL_LOCALE);
	ATF_REQUIRE(en != (locale_t)0);
	ATF_CHECK(strcoll_l(ae, "zebra", sv) > 0);
	ATF_CHECK(strcoll_l(ae, "zebra", en) < 0);
	ATF_CHECK(strcoll(ae, "zebra") < 0);
	ATF_REQUIRE(setlocale(LC_ALL, "sv_SE.UTF-8") != NULL);
	ATF_CHECK(strcoll(ae, "zebra") > 0);
	ATF_CHECK(strcoll_l(ae, "zebra", en) < 0);
	ATF_CHECK(strcoll_l(ae, "zebra", sv) > 0);
	freelocale(en);
	freelocale(sv);
}

ATF_TC(mixed_categories);
ATF_TC_HEAD(mixed_categories, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "LC_COLLATE and LC_CTYPE from different locales of one codeset");
}
ATF_TC_BODY(mixed_categories, tc)
{

	ATF_REQUIRE(setlocale(LC_ALL, "C") != NULL);
	ATF_REQUIRE(setlocale(LC_CTYPE, "en_US.UTF-8") != NULL);
	ATF_REQUIRE(setlocale(LC_COLLATE, "sv_SE.UTF-8") != NULL);
	ATF_CHECK(strcoll("\xc3\xa4rlig", "zebra") > 0);
	ATF_REQUIRE(setlocale(LC_COLLATE, "de_DE.UTF-8") != NULL);
	ATF_CHECK(strcoll("\xc3\xa4rlig", "zebra") < 0);
	/* an invalid sequence falls back to byte order, no failure */
	ATF_CHECK(strcoll("a\xff", "b") != 0);
	ATF_CHECK(strcoll("a\xff", "a\xff") == 0);
}

ATF_TC(no_collation);
ATF_TC_HEAD(no_collation, tc)
{
	atf_tc_set_md_var(tc, "descr",
	    "A locale without LC_COLLATE data collates as C");
}
ATF_TC_BODY(no_collation, tc)
{

	if (setlocale(LC_ALL, "ja_JP.ISO-2022-JP") == NULL)
		atf_tc_skip("no ja_JP.ISO-2022-JP locale");
	ATF_CHECK(strcoll("B", "a") < 0);
	ATF_CHECK(strcoll("a", "a") == 0);
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, orders);
	ATF_TP_ADD_TC(tp, c_locale);
	ATF_TP_ADD_TC(tp, explicit_locale);
	ATF_TP_ADD_TC(tp, mixed_categories);
	ATF_TP_ADD_TC(tp, no_collation);

	return atf_no_error();
}
