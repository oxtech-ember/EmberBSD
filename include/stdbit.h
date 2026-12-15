/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*-
 * Copyright (c) 2001, 2004 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Klaus Klein.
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
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * ISO/IEC 9899:2024 (C23) 7.18: bit and byte utilities.
 */

#ifndef _STDBIT_H_
#define _STDBIT_H_

#define	__STDC_VERSION_STDBIT_H__	202311L

#include <sys/cdefs.h>
#include <machine/ansi.h>
#include <machine/int_types.h>
#include <sys/common_int_least.h>

/* 7.18.1: size_t and the exact- and minimum-width integer types */
#ifdef	_BSD_SIZE_T_
typedef	_BSD_SIZE_T_	size_t;
#undef	_BSD_SIZE_T_
#endif

#ifndef	_BSD_INT8_T_
typedef	__int8_t	int8_t;
#define	_BSD_INT8_T_
#endif

#ifndef	_BSD_UINT8_T_
typedef	__uint8_t	uint8_t;
#define	_BSD_UINT8_T_
#endif

#ifndef	_BSD_INT16_T_
typedef	__int16_t	int16_t;
#define	_BSD_INT16_T_
#endif

#ifndef	_BSD_UINT16_T_
typedef	__uint16_t	uint16_t;
#define	_BSD_UINT16_T_
#endif

#ifndef	_BSD_INT32_T_
typedef	__int32_t	int32_t;
#define	_BSD_INT32_T_
#endif

#ifndef	_BSD_UINT32_T_
typedef	__uint32_t	uint32_t;
#define	_BSD_UINT32_T_
#endif

#ifndef	_BSD_INT64_T_
typedef	__int64_t	int64_t;
#define	_BSD_INT64_T_
#endif

#ifndef	_BSD_UINT64_T_
typedef	__uint64_t	uint64_t;
#define	_BSD_UINT64_T_
#endif

/* 7.18.2: endian macros, from the compiler's view of the target */
#define	__STDC_ENDIAN_LITTLE__	__ORDER_LITTLE_ENDIAN__
#define	__STDC_ENDIAN_BIG__	__ORDER_BIG_ENDIAN__
#define	__STDC_ENDIAN_NATIVE__	__BYTE_ORDER__

#ifdef __cplusplus
#define	__stdbit_bool	bool
#else
#define	__stdbit_bool	_Bool
#endif

__BEGIN_DECLS
unsigned int	stdc_leading_zeros_uc(unsigned char) __constfunc;
unsigned int	stdc_leading_zeros_us(unsigned short) __constfunc;
unsigned int	stdc_leading_zeros_ui(unsigned int) __constfunc;
unsigned int	stdc_leading_zeros_ul(unsigned long) __constfunc;
unsigned int	stdc_leading_zeros_ull(unsigned long long) __constfunc;

unsigned int	stdc_leading_ones_uc(unsigned char) __constfunc;
unsigned int	stdc_leading_ones_us(unsigned short) __constfunc;
unsigned int	stdc_leading_ones_ui(unsigned int) __constfunc;
unsigned int	stdc_leading_ones_ul(unsigned long) __constfunc;
unsigned int	stdc_leading_ones_ull(unsigned long long) __constfunc;

unsigned int	stdc_trailing_zeros_uc(unsigned char) __constfunc;
unsigned int	stdc_trailing_zeros_us(unsigned short) __constfunc;
unsigned int	stdc_trailing_zeros_ui(unsigned int) __constfunc;
unsigned int	stdc_trailing_zeros_ul(unsigned long) __constfunc;
unsigned int	stdc_trailing_zeros_ull(unsigned long long) __constfunc;

unsigned int	stdc_trailing_ones_uc(unsigned char) __constfunc;
unsigned int	stdc_trailing_ones_us(unsigned short) __constfunc;
unsigned int	stdc_trailing_ones_ui(unsigned int) __constfunc;
unsigned int	stdc_trailing_ones_ul(unsigned long) __constfunc;
unsigned int	stdc_trailing_ones_ull(unsigned long long) __constfunc;

unsigned int	stdc_first_leading_zero_uc(unsigned char) __constfunc;
unsigned int	stdc_first_leading_zero_us(unsigned short) __constfunc;
unsigned int	stdc_first_leading_zero_ui(unsigned int) __constfunc;
unsigned int	stdc_first_leading_zero_ul(unsigned long) __constfunc;
unsigned int	stdc_first_leading_zero_ull(unsigned long long) __constfunc;

unsigned int	stdc_first_leading_one_uc(unsigned char) __constfunc;
unsigned int	stdc_first_leading_one_us(unsigned short) __constfunc;
unsigned int	stdc_first_leading_one_ui(unsigned int) __constfunc;
unsigned int	stdc_first_leading_one_ul(unsigned long) __constfunc;
unsigned int	stdc_first_leading_one_ull(unsigned long long) __constfunc;

unsigned int	stdc_first_trailing_zero_uc(unsigned char) __constfunc;
unsigned int	stdc_first_trailing_zero_us(unsigned short) __constfunc;
unsigned int	stdc_first_trailing_zero_ui(unsigned int) __constfunc;
unsigned int	stdc_first_trailing_zero_ul(unsigned long) __constfunc;
unsigned int	stdc_first_trailing_zero_ull(unsigned long long) __constfunc;

unsigned int	stdc_first_trailing_one_uc(unsigned char) __constfunc;
unsigned int	stdc_first_trailing_one_us(unsigned short) __constfunc;
unsigned int	stdc_first_trailing_one_ui(unsigned int) __constfunc;
unsigned int	stdc_first_trailing_one_ul(unsigned long) __constfunc;
unsigned int	stdc_first_trailing_one_ull(unsigned long long) __constfunc;

unsigned int	stdc_count_zeros_uc(unsigned char) __constfunc;
unsigned int	stdc_count_zeros_us(unsigned short) __constfunc;
unsigned int	stdc_count_zeros_ui(unsigned int) __constfunc;
unsigned int	stdc_count_zeros_ul(unsigned long) __constfunc;
unsigned int	stdc_count_zeros_ull(unsigned long long) __constfunc;

unsigned int	stdc_count_ones_uc(unsigned char) __constfunc;
unsigned int	stdc_count_ones_us(unsigned short) __constfunc;
unsigned int	stdc_count_ones_ui(unsigned int) __constfunc;
unsigned int	stdc_count_ones_ul(unsigned long) __constfunc;
unsigned int	stdc_count_ones_ull(unsigned long long) __constfunc;

__stdbit_bool	stdc_has_single_bit_uc(unsigned char) __constfunc;
__stdbit_bool	stdc_has_single_bit_us(unsigned short) __constfunc;
__stdbit_bool	stdc_has_single_bit_ui(unsigned int) __constfunc;
__stdbit_bool	stdc_has_single_bit_ul(unsigned long) __constfunc;
__stdbit_bool	stdc_has_single_bit_ull(unsigned long long) __constfunc;

unsigned int	stdc_bit_width_uc(unsigned char) __constfunc;
unsigned int	stdc_bit_width_us(unsigned short) __constfunc;
unsigned int	stdc_bit_width_ui(unsigned int) __constfunc;
unsigned int	stdc_bit_width_ul(unsigned long) __constfunc;
unsigned int	stdc_bit_width_ull(unsigned long long) __constfunc;

unsigned char	stdc_bit_floor_uc(unsigned char) __constfunc;
unsigned short	stdc_bit_floor_us(unsigned short) __constfunc;
unsigned int	stdc_bit_floor_ui(unsigned int) __constfunc;
unsigned long	stdc_bit_floor_ul(unsigned long) __constfunc;
unsigned long long	stdc_bit_floor_ull(unsigned long long) __constfunc;

unsigned char	stdc_bit_ceil_uc(unsigned char) __constfunc;
unsigned short	stdc_bit_ceil_us(unsigned short) __constfunc;
unsigned int	stdc_bit_ceil_ui(unsigned int) __constfunc;
unsigned long	stdc_bit_ceil_ul(unsigned long) __constfunc;
unsigned long long	stdc_bit_ceil_ull(unsigned long long) __constfunc;
__END_DECLS

#undef	__stdbit_bool

/*
 * The type-generic forms.  The compiler builtins take every standard
 * and extended unsigned integer type plus unsigned _BitInt(N), reject
 * bool, plain char, signed and enumerated types with a diagnostic, and
 * evaluate the argument once, as 7.18 requires.
 */
#ifndef __cplusplus
#define	stdc_leading_zeros(__x)	__builtin_stdc_leading_zeros(__x)
#define	stdc_leading_ones(__x)	__builtin_stdc_leading_ones(__x)
#define	stdc_trailing_zeros(__x)	__builtin_stdc_trailing_zeros(__x)
#define	stdc_trailing_ones(__x)	__builtin_stdc_trailing_ones(__x)
#define	stdc_first_leading_zero(__x)	__builtin_stdc_first_leading_zero(__x)
#define	stdc_first_leading_one(__x)	__builtin_stdc_first_leading_one(__x)
#define	stdc_first_trailing_zero(__x)	__builtin_stdc_first_trailing_zero(__x)
#define	stdc_first_trailing_one(__x)	__builtin_stdc_first_trailing_one(__x)
#define	stdc_count_zeros(__x)	__builtin_stdc_count_zeros(__x)
#define	stdc_count_ones(__x)	__builtin_stdc_count_ones(__x)
#define	stdc_has_single_bit(__x)	__builtin_stdc_has_single_bit(__x)
#define	stdc_bit_width(__x)	__builtin_stdc_bit_width(__x)
#define	stdc_bit_floor(__x)	__builtin_stdc_bit_floor(__x)
#define	stdc_bit_ceil(__x)	__builtin_stdc_bit_ceil(__x)
#endif

#endif /* !_STDBIT_H_ */
