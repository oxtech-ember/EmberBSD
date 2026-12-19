/*	SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 The EmberBSD Project contributors.
 * Developed with AI assistance.
 */

/*
 * Functions of the GCC libgcc_s interface that compiler-rt does not have.
 */

#include <stddef.h>
#include <stdint.h>

typedef int ti_int __attribute__((__mode__(__TI__)));
typedef float tf_float __attribute__((__mode__(__TF__)));

/* The layout is the emulated TLS control object of emutls.c. */
struct emutls_control {
	uintptr_t size;
	uintptr_t align;
	union {
		uintptr_t index;
		void *address;
	} object;
	void *value;
};

int __clrsbdi2(int64_t);
int __clrsbti2(ti_int);
tf_float __negtf2(tf_float);
void __emutls_register_common(struct emutls_control *, uintptr_t, uintptr_t,
    void *);

/* Count the bits that repeat the sign bit. */
int
__clrsbdi2(int64_t x)
{
	uint64_t u;

	u = (uint64_t)(x < 0 ? ~x : x);
	return u == 0 ? 63 : __builtin_clzll(u) - 1;
}

int
__clrsbti2(ti_int x)
{
	int64_t high, low, sign;

	high = (int64_t)(x >> 64);
	low = (int64_t)x;
	sign = high >> 63;
	if (high != sign)
		return __clrsbdi2(high);
	if (low >> 63 != sign)
		return 63;
	return 64 + __clrsbdi2(low);
}

tf_float
__negtf2(tf_float a)
{

	return -a;
}

/*
 * A common TLS symbol can have a different size in each object. Keep the
 * largest size and alignment, and only an initial value of that size.
 */
void
__emutls_register_common(struct emutls_control *control, uintptr_t size,
    uintptr_t align, void *value)
{

	if (control->size < size) {
		control->size = size;
		control->value = NULL;
	}
	if (control->align < align)
		control->align = align;
	if (value != NULL && control->size == size)
		control->value = value;
}
