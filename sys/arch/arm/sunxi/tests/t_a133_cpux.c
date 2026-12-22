/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD; checks for the A100/A133 CPU clock decoder. */
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef unsigned int u_int;
/* A BSD host already has these macros from <sys/cdefs.h>. */
#undef __BIT
#define __BIT(n) (UINT32_C(1) << (n))
#undef __BITS
#define __BITS(h, l) ((UINT32_MAX >> (31 - (h))) & (UINT32_MAX << (l)))
#undef __SHIFTOUT
#define __SHIFTOUT(v, m) (((v) & (m)) / ((m) & (0U - (m))))

#include "../sun50i_a100_cpux.h"

/* Enabled, locked PLL_CPUX with the given fields. */
static uint32_t
pll(u_int n_field, u_int m_field, u_int p_field)
{

	return __BIT(31) | __BIT(29) | __BIT(28) | __BIT(27) |
	    (p_field << 16) | (n_field << 8) | m_field;
}

int
main(void)
{
	/* 24 MHz * 42 = 1008 MHz, the vendor's usual boot point. */
	assert(sun50i_a100_pll_cpux_decode(pll(41, 0, 0)) == 1008000000);
	assert(sun50i_a100_pll_cpux_decode(pll(66, 0, 0)) == 1608000000);
	assert(sun50i_a100_pll_cpux_decode(pll(41, 0, 1)) == 504000000);
	assert(sun50i_a100_pll_cpux_decode(pll(41, 1, 0)) == 504000000);
	/* A gated or disabled PLL gives no rate. */
	assert(sun50i_a100_pll_cpux_decode(pll(41, 0, 0) & ~__BIT(31)) == 0);
	assert(sun50i_a100_pll_cpux_decode(pll(41, 0, 0) & ~__BIT(27)) == 0);

	const uint32_t p = pll(41, 0, 0);
	assert(sun50i_a100_cpux_decode(0U << 24, p, 600000000) == 24000000);
	assert(sun50i_a100_cpux_decode(1U << 24, p, 600000000) == 32768);
	assert(sun50i_a100_cpux_decode(2U << 24, p, 600000000) == 16000000);
	assert(sun50i_a100_cpux_decode(3U << 24, p, 600000000) == 1008000000);
	assert(sun50i_a100_cpux_decode(4U << 24, p, 600000000) == 600000000);
	assert(sun50i_a100_cpux_decode(5U << 24, p, 600000000) == 0);
	/* The divider fields do not change the source decode. */
	assert(sun50i_a100_cpux_decode((3U << 24) | 0x301, p, 0) == 1008000000);
	assert(strcmp(sun50i_a100_cpux_source(3U << 24), "pll_cpux") == 0);
	assert(strcmp(sun50i_a100_cpux_source(7U << 24), "reserved") == 0);
	puts("PASS: A133 CPU clock decode");
	return 0;
}
