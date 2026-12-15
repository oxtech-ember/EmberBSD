/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * ISO/IEC 9899:2024 (C23) 7.20: checked integer arithmetic.
 */

#ifndef _STDCKDINT_H_
#define _STDCKDINT_H_

#define	__STDC_VERSION_STDCKDINT_H__	202311L

#include <sys/cdefs.h>

#ifdef __cplusplus

#define	ckd_add(__r, __a, __b)	\
	((bool)__builtin_add_overflow((__a), (__b), (__r)))
#define	ckd_sub(__r, __a, __b)	\
	((bool)__builtin_sub_overflow((__a), (__b), (__r)))
#define	ckd_mul(__r, __a, __b)	\
	((bool)__builtin_mul_overflow((__a), (__b), (__r)))

#else /* !__cplusplus */

/*
 * 7.20.1p3 allows every integer type except plain char, bool,
 * bit-precise and enumerated types, and p4 recommends a diagnostic for
 * the others.  The builtins accept all of them, so check here, at
 * compile time and without evaluating anything: _Generic lists the
 * allowed types, so plain char, bool and _BitInt(N) fail the static
 * assertion.  An enumerated type is compatible with its underlying
 * integer type and passes.
 */
#ifdef __SIZEOF_INT128__
#define	__CKD_INT128	__int128: 1, unsigned __int128: 1,
#else
#define	__CKD_INT128
#endif

#define	__ckd_ok(__x)	_Generic((__x),					\
	signed char: 1, unsigned char: 1,				\
	short: 1, unsigned short: 1,					\
	int: 1, unsigned int: 1,					\
	long: 1, unsigned long: 1,					\
	long long: 1, unsigned long long: 1,				\
	__CKD_INT128							\
	default: 0)

#define	__ckd_check(__r, __a, __b)					\
	((void)sizeof(struct {						\
		_Static_assert(__ckd_ok(*(__r)),			\
		    "ckd_*: the result must point to an integer type "	\
		    "other than plain char, bool and _BitInt(N)");	\
		_Static_assert(__ckd_ok(__a) && __ckd_ok(__b),		\
		    "ckd_*: operands must have an integer type "	\
		    "other than plain char, bool and _BitInt(N)");	\
		int __ckd_unused;					\
	}))

#define	ckd_add(__r, __a, __b)						\
	(__ckd_check(__r, __a, __b),					\
	(_Bool)__builtin_add_overflow((__a), (__b), (__r)))
#define	ckd_sub(__r, __a, __b)						\
	(__ckd_check(__r, __a, __b),					\
	(_Bool)__builtin_sub_overflow((__a), (__b), (__r)))
#define	ckd_mul(__r, __a, __b)						\
	(__ckd_check(__r, __a, __b),					\
	(_Bool)__builtin_mul_overflow((__a), (__b), (__r)))

#endif /* !__cplusplus */

#endif /* !_STDCKDINT_H_ */
