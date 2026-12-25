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
 * The string functions against byte-at-a-time models, with random
 * lengths, alignments and contents.  Many versions read whole words or
 * vectors, so the strings are placed at the very end or start of mapped
 * memory: reading into another page faults.  Copies must leave the bytes
 * around the destination alone.
 */

#include <sys/mman.h>

#include <atf-c.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ATF_REQUIRE_EQ as an expression */
#define	ATF_REQUIRE_EQ_FN(a, b)	same((a) == (b), #a)

#define	ROUNDS	50000
#define	SPACE	(2 * pagesize)

static size_t pagesize;
static uint64_t seed;

static uint32_t
rnd(uint32_t n)
{

	seed ^= seed << 13;
	seed ^= seed >> 7;
	seed ^= seed << 17;
	return (uint32_t)((seed * 2685821657736338717ULL) >> 33) % n;
}

static void
same(bool ok, const char *what)
{

	ATF_REQUIRE_MSG(ok, "%s: wrong return value", what);
}

static int
sign(int x)
{

	return (x > 0) - (x < 0);
}

/* Two pages between two that cannot be touched. */
static char *
region(void)
{
	char *p = mmap(NULL, 4 * pagesize, PROT_READ | PROT_WRITE,
	    MAP_PRIVATE | MAP_ANON, -1, 0);

	ATF_REQUIRE(p != MAP_FAILED);
	ATF_REQUIRE(mprotect(p, pagesize, PROT_NONE) == 0);
	ATF_REQUIRE(mprotect(p + 3 * pagesize, pagesize, PROT_NONE) == 0);
	return p + pagesize;
}

/* A place for n bytes in it: at its end, near its start, or across pages. */
static char *
place(char *space, size_t n)
{

	switch (rnd(3)) {
	case 0:
		return space + SPACE - n;
	case 1:
		return space + rnd(64);
	default:
		return space + pagesize - rnd((uint32_t)n + 1);
	}
}

/* A random string of n characters, few or many of them different. */
static char *
string(char *space, size_t n, uint32_t range)
{
	char *s = place(space, n + 1);

	for (size_t i = 0; i < n; i++)
		s[i] = rnd(16) ? (char)(1 + rnd(range)) :
		    (char)(128 + rnd(128));
	s[n] = '\0';
	return s;
}

static size_t
length(void)
{

	return rnd(4) ? rnd(80) : rnd(400);
}

static uint32_t
range(void)
{

	return rnd(3) ? 1 + rnd(4) : 1 + 60 * rnd(4);
}

static void
start(void)
{
	const char *s = getenv("T_STRING_RANDOM_SEED");

	seed = s != NULL ? strtoull(s, NULL, 0) : arc4random() | 1ULL << 40;
	printf("T_STRING_RANDOM_SEED=%#llx\n", (unsigned long long)seed);
	pagesize = (size_t)sysconf(_SC_PAGESIZE);
}

ATF_TC_WITHOUT_HEAD(search);
ATF_TC_BODY(search, tc)
{
	start();
	char *space = region();

	for (int round = 0; round < ROUNDS; round++) {
		size_t n = length(), i, m;
		uint32_t rg = range();
		const char *s = string(space, n, rg), *first, *last;
		/* The functions take the character converted to char. */
		int c = (rnd(6) ? (int)(1 + rnd(rg)) : (int)rnd(256)) |
		    (rnd(2) ? 0 : (int)rnd(1 << 20) << 8);
		char ch = (char)c;

		ATF_REQUIRE_EQ(strlen(s), n);
		m = rnd((uint32_t)n + 3);
		ATF_REQUIRE_EQ(strnlen(s, m), m < n ? m : n);

		first = last = NULL;
		for (i = 0; i <= n; i++)
			if (s[i] == ch) {
				if (first == NULL)
					first = s + i;
				last = s + i;
			}
		ATF_REQUIRE_EQ(strchr(s, c), first);
		ATF_REQUIRE_EQ(strrchr(s, c), last);
		ATF_REQUIRE_EQ(strchrnul(s, c), first != NULL ? first : s + n);

		m = rnd((uint32_t)n + 2);
		first = last = NULL;
		for (i = 0; i < m; i++)
			if (s[i] == ch) {
				if (first == NULL)
					first = s + i;
				last = s + i;
			}
		ATF_REQUIRE_EQ(memchr(s, c, m), first);
		ATF_REQUIRE_EQ(memrchr(s, c, m), last);
	}
}

ATF_TC_WITHOUT_HEAD(compare);
ATF_TC_BODY(compare, tc)
{
	start();
	char *aspace = region(), *bspace = region();

	for (int round = 0; round < ROUNDS; round++) {
		size_t an = length(), bn = rnd(3) ? an : rnd((uint32_t)an + 4);
		size_t i, m;
		uint32_t rg = range();
		const char *a = string(aspace, an, rg);
		char *b = string(bspace, bn, rg);
		int want;

		/* Mostly equal, so that the difference comes late. */
		memcpy(b, a, an < bn ? an : bn);
		if (bn != 0 && rnd(2))
			b[rnd((uint32_t)bn)] = (char)(1 + rnd(255));

		for (i = 0; a[i] == b[i] && a[i] != '\0'; i++)
			continue;
		want = sign((unsigned char)a[i] - (unsigned char)b[i]);
		ATF_REQUIRE_EQ(sign(strcmp(a, b)), want);
		m = rnd(4) ? rnd((uint32_t)an + 3) : SIZE_MAX;
		ATF_REQUIRE_EQ(sign(strncmp(a, b, m)), i < m ? want : 0);

		m = rnd((uint32_t)(an < bn ? an : bn) + 2);
		for (i = 0; i < m && a[i] == b[i]; i++)
			continue;
		want = i < m ?
		    sign((unsigned char)a[i] - (unsigned char)b[i]) : 0;
		ATF_REQUIRE_EQ(sign(memcmp(a, b, m)), want);
		ATF_REQUIRE_EQ(bcmp(a, b, m) != 0, want != 0);
	}
}

ATF_TC_WITHOUT_HEAD(span);
ATF_TC_BODY(span, tc)
{
	start();
	char *space = region(), *setspace = region();

	for (int round = 0; round < ROUNDS; round++) {
		uint32_t rg = range();
		const char *s = string(space, length(), rg);
		const char *set = string(setspace, rnd(3) ? rnd(5) : rnd(40),
		    rnd(2) ? rg : 255);
		bool in[256] = { false };
		size_t i;

		for (i = 0; set[i] != '\0'; i++)
			in[(unsigned char)set[i]] = true;
		for (i = 0; in[(unsigned char)s[i]]; i++)
			continue;
		ATF_REQUIRE_EQ(strspn(s, set), i);
		in[0] = true;
		for (i = 0; !in[(unsigned char)s[i]]; i++)
			continue;
		ATF_REQUIRE_EQ(strcspn(s, set), i);
		ATF_REQUIRE_EQ(strpbrk(s, set), s[i] != '\0' ? s + i : NULL);
	}
}

/*
 * Run a copy to a destination of size bytes in both dspace and the model,
 * which then have to be the same everywhere.
 */
#define	COPY(size, call, model) do {					\
	size_t z = (size);						\
	char *d = place(dspace, z), *want = copy + (d - dspace);	\
	memset(dspace, 0x5a, SPACE);					\
	memset(copy, 0x5a, SPACE);					\
	model;								\
	call;								\
	ATF_REQUIRE_MSG(memcmp(dspace, copy, SPACE) == 0,		\
	    "%s: n=%zu size=%zu", #call, n, z);				\
} while (0)

ATF_TC_WITHOUT_HEAD(copy);
ATF_TC_BODY(copy, tc)
{
	start();
	char *space = region(), *dspace = region();
	char *copy = malloc(SPACE);

	ATF_REQUIRE(copy != NULL);
	for (int round = 0; round < ROUNDS / 5; round++) {
		size_t n = length(), p = rnd(70), q;
		uint32_t rg = range();
		const char *s = string(space, n, rg);
		char ch = (char)(1 + rnd(rg));

		COPY(n + 1, ATF_REQUIRE_EQ(stpcpy(d, s), d + n),
		    memcpy(want, s, n + 1));
		COPY(n + 1, ATF_REQUIRE_EQ(strcpy(d, s), d),
		    memcpy(want, s, n + 1));
		COPY(rnd((uint32_t)n + 8),
		    ATF_REQUIRE_EQ(stpncpy(d, s, z), d + (n < z ? n : z)),
		    (q = n < z ? n : z, memcpy(want, s, q),
		    memset(want + q, 0, z - q)));
		COPY(rnd((uint32_t)n + 8),
		    ATF_REQUIRE_EQ(strncpy(d, s, z), d),
		    (q = n < z ? n : z, memcpy(want, s, q),
		    memset(want + q, 0, z - q)));
		COPY(rnd((uint32_t)n + 8),
		    ATF_REQUIRE_EQ(strlcpy(d, s, z), n),
		    if (z != 0) {
			q = n < z - 1 ? n : z - 1;
			memcpy(want, s, q);
			want[q] = '\0';
		    });
		COPY(p + n + 1,
		    (memset(d, 'q', p), d[p] = '\0',
		    ATF_REQUIRE_EQ_FN(strcat(d, s), d)),
		    (memset(want, 'q', p), memcpy(want + p, s, n + 1)));
		q = rnd((uint32_t)n + 3);
		COPY(p + (q < n ? q : n) + 1,
		    (memset(d, 'q', p), d[p] = '\0',
		    ATF_REQUIRE_EQ_FN(strncat(d, s, q), d)),
		    (memset(want, 'q', p), memcpy(want + p, s, q < n ? q : n),
		    want[z - 1] = '\0'));
		COPY(p + 1 + rnd((uint32_t)n + 8),
		    (memset(d, 'q', p), d[p] = '\0',
		    ATF_REQUIRE_EQ_FN(strlcat(d, s, z), p + n)),
		    (memset(want, 'q', p), q = n < z - p - 1 ? n : z - p - 1,
		    memcpy(want + p, s, q), want[p + q] = '\0'));
		COPY(rnd((uint32_t)n + 2),
		    ATF_REQUIRE_EQ(memccpy(d, s, ch, z),
			q < z ? d + q + 1 : NULL),
		    { for (q = 0; q < z && s[q] != ch; q++)
			continue;
		    memcpy(want, s, q < z ? q + 1 : z); });
	}
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, search);
	ATF_TP_ADD_TC(tp, compare);
	ATF_TP_ADD_TC(tp, span);
	ATF_TP_ADD_TC(tp, copy);
	return atf_no_error();
}
