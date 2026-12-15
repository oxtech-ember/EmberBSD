/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * The 70 typed functions of <stdbit.h> (C23 7.18.3-7.18.16), five per
 * operation, each a call of the compiler's type-generic builtin on its
 * own argument type: the builtin counts in that type's width, so the
 * narrow forms see no promotion.
 */

#include <sys/cdefs.h>
#include <stdbool.h>
#include <stdbit.h>

#define	STDBIT_ONE(name, sfx, rtype, atype, builtin)			\
rtype									\
name ## _ ## sfx(atype __x)						\
{									\
	return builtin(__x);						\
}

/* unsigned int result */
#define	STDBIT_UINT(name, builtin)					\
	STDBIT_ONE(name, uc, unsigned int, unsigned char, builtin)	\
	STDBIT_ONE(name, us, unsigned int, unsigned short, builtin)	\
	STDBIT_ONE(name, ui, unsigned int, unsigned int, builtin)	\
	STDBIT_ONE(name, ul, unsigned int, unsigned long, builtin)	\
	STDBIT_ONE(name, ull, unsigned int, unsigned long long, builtin)

/* bool result */
#define	STDBIT_BOOL(name, builtin)					\
	STDBIT_ONE(name, uc, bool, unsigned char, builtin)		\
	STDBIT_ONE(name, us, bool, unsigned short, builtin)		\
	STDBIT_ONE(name, ui, bool, unsigned int, builtin)		\
	STDBIT_ONE(name, ul, bool, unsigned long, builtin)		\
	STDBIT_ONE(name, ull, bool, unsigned long long, builtin)

/* result of the argument type */
#define	STDBIT_SAME(name, builtin)					\
	STDBIT_ONE(name, uc, unsigned char, unsigned char, builtin)	\
	STDBIT_ONE(name, us, unsigned short, unsigned short, builtin)	\
	STDBIT_ONE(name, ui, unsigned int, unsigned int, builtin)	\
	STDBIT_ONE(name, ul, unsigned long, unsigned long, builtin)	\
	STDBIT_ONE(name, ull, unsigned long long, unsigned long long, builtin)
