/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Link the integer and SSE2 routines under private names.  Every sample
 * uses the same indirect call site.  No installed libc needs to change.
 */
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/param.h>

#include <err.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef size_t (*length_fn)(const char *);
typedef char *(*copy_fn)(char *, const char *);
size_t integer_strlen(const char *);
size_t vector_strlen(const char *);
char *integer_strcpy(char *, const char *);
char *vector_strcpy(char *, const char *);
char *vector_stpcpy(char *, const char *);

static volatile uintptr_t sink;
static const size_t lengths[] = { 8, 32, 128, 1024, 4096 };
static const unsigned offsets[] = { 0, 1, 7, 15 };

static uint64_t
now(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		err(1, "clock_gettime");
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static char *
region(void)
{
	size_t pg = (size_t)getpagesize();
	char *p = mmap(NULL, 4 * pg, PROT_READ | PROT_WRITE,
	    MAP_ANON | MAP_PRIVATE, -1, 0);

	if (p == MAP_FAILED || mprotect(p, pg, PROT_NONE) != 0 ||
	    mprotect(p + 3 * pg, pg, PROT_NONE) != 0)
		err(1, "allocate guarded pages");
	return p + pg;
}

static void
verify(char *src, char *dst, size_t n, int fill)
{
	memset(src, fill, n);
	if (n != 0 && fill == 0x31)
		src[n - 1] = 0x32;
	src[n] = 0;
	if (integer_strlen(src) != n || vector_strlen(src) != n)
		errx(1, "length mismatch at %zu", n);
	const copy_fn f[] = { integer_strcpy, vector_strcpy, vector_stpcpy };
	for (size_t i = 0; i < __arraycount(f); i++) {
		memset(dst, 0x5a, n + 1);
		char *result = f[i](dst, src);
		if (result != dst + (i == 2 ? n : 0) || memcmp(src, dst, n + 1))
			errx(1, "copy mismatch at %zu, version %zu", n, i);
	}
}

static uint64_t __attribute__((noinline))
measure(length_fn len, copy_fn copy, char *src, char *dst, size_t rounds)
{
	uintptr_t total = 0;
	uint64_t start = now();

	if (len != NULL) {
		for (size_t i = 0; i < rounds; i++)
			total += len(src);
	} else {
		for (size_t i = 0; i < rounds; i++)
			total += (uintptr_t)copy(dst, src);
	}
	uint64_t elapsed = now() - start;
	sink = total;
	return elapsed;
}

/* Use the middle pair of the four samples for each implementation. */
static double
middle(double a, double b, double c, double d)
{
	double sum = a + b + c + d;
	double low = MIN(MIN(a, b), MIN(c, d));
	double high = MAX(MAX(a, b), MAX(c, d));

	return (sum - low - high) / 2;
}

static double
compare(const char *name, length_fn a, length_fn b, copy_fn c, copy_fn d,
    char *src, char *dst, size_t n, unsigned x, unsigned y, uint64_t ns)
{
	size_t count = 16;
	const unsigned order[] = { 0, 1, 1, 0, 1, 0, 0, 1 };
	uint64_t t[__arraycount(order)];

	/* Set one loop count for both paths. Discard the calibration. */
	for (;;) {
		uint64_t t1 = measure(a, c, src + x, dst + y, count);
		uint64_t t2 = measure(b, d, src + x, dst + y, count);
		if (t1 >= ns && t2 >= ns)
			break;
		if (count >= 1U << 28)
			errx(1, "timer did not advance");
		count *= 2;
	}
	for (size_t i = 0; i < __arraycount(order); i++) {
		t[i] = measure(order[i] ? b : a, order[i] ? d : c,
		    src + x, dst + y, count);
	}
	printf("PAIR %s %zu %u %u %zu", name, n, x, y, count);
	for (size_t i = 0; i < __arraycount(t); i++)
		printf(" %" PRIu64, t[i]);
	putchar('\n');
	return middle(t[0], t[3], t[5], t[6]) /
	    middle(t[1], t[2], t[4], t[7]);
}

int
main(int argc, char **argv)
{
	char *src = region(), *dst = region();
	size_t end = 2 * (size_t)getpagesize();
	uint64_t ns = 5000000;

	if (argc == 2 && strcmp(argv[1], "-q") == 0)
		ns = 500000;
	else if (argc != 1)
		errx(1, "usage: %s [-q]", argv[0]);
	for (size_t n = 0; n <= 256; n++) {
		verify(src + end - n - 1, dst + end - n - 1, n, 0xa5);
		verify(src + end - n - 1, dst + (n & 15), n, 0xa5);
		verify(src + (n & 15), dst + end - n - 1, n, 0xa5);
	}
	puts("PAIR name bytes src_offset dst_offset calls ns[A B B A B A A B]");
	puts("RATIO bytes strlen strcpy stpcpy/strcpy (larger favors B)");
	for (size_t i = 0; i < __arraycount(lengths); i++) {
		const size_t n = lengths[i];
		double ratios[3][__arraycount(offsets)];

		for (size_t j = 0; j < __arraycount(offsets); j++) {
			unsigned x = offsets[j], y = x;
			verify(src + x, dst + y, n, 0x31);
			if (x < 2)
				verify(src + x, dst + (1 - x), n, 0x31);
			if (x < 2) {
				compare("strcpy", NULL, NULL, integer_strcpy,
				    vector_strcpy, src, dst, n, x, 1 - x, ns);
			}
			ratios[0][j] = compare("strlen", integer_strlen,
			    vector_strlen, NULL, NULL, src, dst, n, x, y, ns);
			ratios[1][j] = compare("strcpy", NULL, NULL,
			    integer_strcpy, vector_strcpy, src, dst, n, x, y, ns);
			ratios[2][j] = compare("wrapper", NULL, NULL,
			    vector_stpcpy, vector_strcpy, src, dst, n, x, y, ns);
		}
		printf("RATIO %zu", n);
		for (size_t j = 0; j < __arraycount(ratios); j++) {
			const double *r = ratios[j];
			printf(" %.3f", middle(r[0], r[1], r[2], r[3]));
		}
		putchar('\n');
	}
	if (munmap(src - end / 2, 2 * end) || munmap(dst - end / 2, 2 * end))
		err(1, "release guarded pages");
	puts("DONE");
	return 0;
}
