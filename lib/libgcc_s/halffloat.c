/*	SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (c) 2026 The EmberBSD Project contributors.
 * Developed with AI assistance.
 */

/*
 * AArch64 half precision functions of libgcc_s that compiler-rt does not
 * have. A float holds each half value and each product of two of them
 * exactly. A large integer converts to infinity through float as well.
 *
 * The volatile float keeps the compiler from replacing the two conversions
 * with one call to the function that does them.
 */

#include <complex.h>

typedef int ti_int __attribute__((__mode__(__TI__)));
typedef unsigned int tu_int __attribute__((__mode__(__TI__)));

ti_int __fixhfti(_Float16);
tu_int __fixunshfti(_Float16);
_Float16 __floattihf(ti_int);
_Float16 __floatuntihf(tu_int);
_Float16 _Complex __mulhc3(_Float16, _Float16, _Float16, _Float16);
_Float16 _Complex __divhc3(_Float16, _Float16, _Float16, _Float16);

ti_int
__fixhfti(_Float16 a)
{
	volatile float f = a;

	return (ti_int)f;
}

tu_int
__fixunshfti(_Float16 a)
{
	volatile float f = a;

	return (tu_int)f;
}

_Float16
__floattihf(ti_int a)
{
	volatile float f = a;

	return (_Float16)f;
}

_Float16
__floatuntihf(tu_int a)
{
	volatile float f = a;

	return (_Float16)f;
}

/* __mulsc3 and __divsc3 give the C Annex G results for the special values. */
_Float16 _Complex
__mulhc3(_Float16 a, _Float16 b, _Float16 c, _Float16 d)
{
	float _Complex r;

	r = __builtin_complex((float)a, (float)b) *
	    __builtin_complex((float)c, (float)d);
	return __builtin_complex((_Float16)crealf(r), (_Float16)cimagf(r));
}

_Float16 _Complex
__divhc3(_Float16 a, _Float16 b, _Float16 c, _Float16 d)
{
	float _Complex r;

	r = __builtin_complex((float)a, (float)b) /
	    __builtin_complex((float)c, (float)d);
	return __builtin_complex((_Float16)crealf(r), (_Float16)cimagf(r));
}
