/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stdbit.h>

/* Check the types before another header supplies them. */
_Static_assert(_Generic(sizeof(int), size_t: 1, default: 0), "size_t");
_Static_assert(sizeof(uint8_t) == 1 && sizeof(int_least64_t) >= 8, "widths");
_Static_assert(__STDC_VERSION_STDBIT_H__ == 202311L, "version macro");

#include <atf-c.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * Check each function's prototype and result with a mask of n low bits.
 * Use the same values to check narrow arguments and the two endpoints.
 */
#define CHECK(op, suffix, type, result, want) do {			\
	_Static_assert(_Generic(&stdc_ ## op ## _ ## suffix,		\
	    result (*)(type): 1, default: 0), #op " prototype");	\
	ATF_CHECK_EQ(stdc_ ## op ## _ ## suffix(mask), (want));		\
} while (0)

#define CHECK_WIDTH(type, suffix) do {					\
	const unsigned w = sizeof(type) * CHAR_BIT;			\
	type mask = 0;							\
									\
	for (unsigned n = 0; n <= w; n++) {				\
		CHECK(leading_zeros, suffix, type, unsigned, w - n);	\
		CHECK(leading_ones, suffix, type, unsigned, n == w ? w : 0); \
		CHECK(trailing_zeros, suffix, type, unsigned, n ? 0 : w); \
		CHECK(trailing_ones, suffix, type, unsigned, n);		\
		CHECK(first_leading_zero, suffix, type, unsigned, n != w); \
		CHECK(first_leading_one, suffix, type, unsigned,		\
		    n ? w - n + 1 : 0);					\
		CHECK(first_trailing_zero, suffix, type, unsigned,	\
		    n == w ? 0 : n + 1);				\
		CHECK(first_trailing_one, suffix, type, unsigned, n != 0); \
		CHECK(count_zeros, suffix, type, unsigned, w - n);	\
		CHECK(count_ones, suffix, type, unsigned, n);		\
		CHECK(has_single_bit, suffix, type, bool, n == 1);	\
		CHECK(bit_width, suffix, type, unsigned, n);		\
		CHECK(bit_floor, suffix, type, type, mask - (mask >> 1)); \
		CHECK(bit_ceil, suffix, type, type,			\
		    n == w ? 0 : n <= 1 ? 1 : mask + 1);		\
		mask = (type)((mask << 1) | 1);				\
	}								\
} while (0)

ATF_TC_WITHOUT_HEAD(functions);
ATF_TC_BODY(functions, tc)
{

	CHECK_WIDTH(unsigned char, uc);
	CHECK_WIDTH(unsigned short, us);
	CHECK_WIDTH(unsigned int, ui);
	CHECK_WIDTH(unsigned long, ul);
	CHECK_WIDTH(unsigned long long, ull);
}

ATF_TC_WITHOUT_HEAD(generic);
ATF_TC_BODY(generic, tc)
{
	const uint32_t word = 0x01020304;
	unsigned char c = 3;

	ATF_CHECK(__STDC_ENDIAN_LITTLE__ != __STDC_ENDIAN_BIG__);
	ATF_CHECK_EQ(__STDC_ENDIAN_NATIVE__,
	    *(const unsigned char *)&word == 4 ?
	    __STDC_ENDIAN_LITTLE__ : __STDC_ENDIAN_BIG__);
	_Static_assert(_Generic(stdc_bit_ceil(c), unsigned char: 1,
	    default: 0), "no promotion");
	_Static_assert(_Generic(stdc_has_single_bit(c), bool: 1,
	    default: 0), "bool result");
	ATF_CHECK_EQ(stdc_leading_zeros(c++), CHAR_BIT - 2);
	ATF_CHECK_EQ(c, 4);
#if defined(__BITINT_MAXWIDTH__) && __BITINT_MAXWIDTH__ >= 37
	ATF_CHECK_EQ(stdc_leading_zeros((unsigned _BitInt(37))1), 36);
#endif
}

ATF_TP_ADD_TCS(tp)
{

	ATF_TP_ADD_TC(tp, functions);
	ATF_TP_ADD_TC(tp, generic);
	return atf_no_error();
}
