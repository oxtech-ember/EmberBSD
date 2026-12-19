/*	SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD (AI-assisted). Call libgcc_s functions on the target. */
/*
 * Build and run on the target, with the library under test:
 *	cc -o libgcc-s-run libgcc-s-run.c -ldl
 *	./libgcc-s-run /path/to/libgcc_s.so.1
 * The program uses dlsym, so that it cannot bind to the copies in libc.
 */
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int ti_int __attribute__((__mode__(__TI__)));
typedef float tf_float __attribute__((__mode__(__TF__)));

static void *library;
static int failures;

static void *
need(const char *name)
{
	Dl_info info;
	void *p;

	p = dlsym(library, name);
	if (p == NULL) {
		fprintf(stderr, "missing %s\n", name);
		exit(2);
	}
	/* A copy of the function in another object does not count. */
	if (dladdr(p, &info) == 0 ||
	    strstr(info.dli_fname, "libgcc_s") == NULL) {
		fprintf(stderr, "%s is not from libgcc_s\n", name);
		exit(2);
	}
	return p;
}

#define CHECK(x) do {							\
	if (!(x)) {							\
		fprintf(stderr, "failed: line %d: %s\n", __LINE__, #x);	\
		failures++;						\
	}								\
} while (0)

struct tls_control {
	uintptr_t size;
	uintptr_t align;
	void *index;
	void *value;
};

/* One CIE, one FDE for a range without code, and the terminator. */
struct eh_frame {
	uint32_t cie_length, cie_id;
	uint8_t version, augmentation, code_align, data_align, ra_register;
	uint8_t cie_pad[3];
	uint32_t fde_length, cie_offset;
	uint64_t pc_begin, pc_range;
	uint32_t terminator;
} __attribute__((__packed__));

struct dwarf_bases {
	void *tbase, *dbase, *func;
};

static char no_code[64];
static struct eh_frame frame = {
	.cie_length = 12, .version = 1, .code_align = 1, .data_align = 0x78,
	.ra_register = 16, .fde_length = 20, .cie_offset = 20,
	.pc_range = sizeof(no_code),
};

static const int tls_initial = 42;
static struct tls_control tls_control = {
	sizeof(int), sizeof(int), NULL, (void *)&tls_initial
};
static void *(*tls_address)(struct tls_control *);

static void *
tls_thread(void *main_address)
{
	int *p;

	p = tls_address(&tls_control);
	CHECK(p != main_address);
	CHECK(*p == 42);
	return NULL;
}

int
main(int argc, char **argv)
{
	int (*popcount)(int64_t), (*clz)(int64_t), (*clrsb)(int64_t);
	int (*clrsbti)(ti_int);
	ti_int (*divti)(ti_int, ti_int);
	tf_float (*addtf)(tf_float, tf_float), (*negtf)(tf_float);
	double _Complex (*muldc)(double, double, double, double);
	double (*powidf)(double, int);
	void (*common)(struct tls_control *, uintptr_t, uintptr_t, void *);
	void (*reg)(const void *, void *);
	void *(*dereg)(const void *);
	const void *(*find)(const void *, struct dwarf_bases *);
	struct dwarf_bases bases;
	void *table[2] = { &frame, NULL };
	void (*reg_table)(void *, void *);
	struct tls_control merged;
	double _Complex z;
	pthread_t thread;
	const uint32_t empty_section = 0;
	void *object[6];
	int *first;

	if (argc != 2) {
		fprintf(stderr, "usage: %s LIBGCC_S\n", argv[0]);
		return 2;
	}
	library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (library == NULL) {
		fprintf(stderr, "%s\n", dlerror());
		return 2;
	}

	popcount = need("__popcountdi2");
	clz = need("__clzdi2");
	clrsb = need("__clrsbdi2");
	clrsbti = need("__clrsbti2");
	divti = need("__divti3");
	addtf = need("__addtf3");
	negtf = need("__negtf2");
	muldc = need("__muldc3");
	powidf = need("__powidf2");

	CHECK(popcount(0) == 0);
	CHECK(popcount(-1) == 64);
	CHECK(popcount(0x5500000000000001LL) == 5);
	CHECK(clz(1) == 63);
	CHECK(clz(-1) == 0);
	CHECK(clrsb(0) == 63);
	CHECK(clrsb(-1) == 63);
	CHECK(clrsb(1) == 62);
	CHECK(clrsb(INT64_MIN) == 0);
	CHECK(clrsbti(0) == 127);
	CHECK(clrsbti(-1) == 127);
	CHECK(clrsbti(1) == 126);
	CHECK(clrsbti((ti_int)1 << 64) == 62);
	CHECK(clrsbti(~((ti_int)1 << 64)) == 62);
	CHECK(divti(-((ti_int)100 << 70), 7) == -((ti_int)100 << 70) / 7);
	CHECK(addtf(1, 2) == 3);
	CHECK(negtf(1) == -1);
	z = muldc(1, 2, 3, 4);
	CHECK(__real__ z == -5 && __imag__ z == 10);
	CHECK(powidf(2, 10) == 1024);

	/* Emulated TLS: one object for each thread, with the initial value. */
	tls_address = need("__emutls_get_address");
	first = tls_address(&tls_control);
	CHECK(*first == 42);
	CHECK(tls_address(&tls_control) == first);
	CHECK(pthread_create(&thread, NULL, tls_thread, first) == 0);
	CHECK(pthread_join(thread, NULL) == 0);
	common = need("__emutls_register_common");
	memset(&merged, 0, sizeof(merged));
	common(&merged, 4, 4, (void *)&tls_initial);
	common(&merged, 16, 8, NULL);
	common(&merged, 4, 4, (void *)&tls_initial);
	CHECK(merged.size == 16 && merged.align == 8 && merged.value == NULL);

	/* The frame registry returns the storage that the caller gave. */
	reg = need("__register_frame_info");
	dereg = need("__deregister_frame_info");
	reg(&empty_section, object);
	CHECK(dereg(&empty_section) == NULL);

	find = need("_Unwind_Find_FDE");
	frame.pc_begin = (uintptr_t)no_code;
	CHECK(find(no_code + 8, &bases) == NULL);
	reg(&frame, object);
	CHECK(find(no_code + 8, &bases) == &frame.fde_length);
	CHECK(dereg(&frame) == object);
	CHECK(find(no_code + 8, &bases) == NULL);

	reg_table = need("__register_frame_info_table");
	reg_table(table, object);
	CHECK(find(no_code + 8, &bases) == &frame.fde_length);
	CHECK(dereg(table) == object);
	CHECK(find(no_code + 8, &bases) == NULL);

	if (failures != 0)
		return 1;
	printf("libgcc_s run test passed\n");
	return 0;
}
