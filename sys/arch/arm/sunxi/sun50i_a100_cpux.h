/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _SUN50I_A100_CPUX_H
#define _SUN50I_A100_CPUX_H

/*
 * Origin: EmberBSD (AI-assisted); A100 and A133 CPU clock.
 * Register layout: Linux ccu-sun50i-a100 and the Allwinner A133 BSP
 * clk-sun50iw10.  PLL_CPUX output is 24 MHz * (N + 1) / ((M + 1) * 2^P).
 */

#define	A100_PLL_CPUX_CTRL_REG		0x000
#define	 A100_PLL_CPUX_ENABLE		__BIT(31)
#define	 A100_PLL_CPUX_LOCK_ENABLE	__BIT(29)
#define	 A100_PLL_CPUX_LOCK		__BIT(28)
#define	 A100_PLL_CPUX_OUTPUT		__BIT(27)
#define	 A100_PLL_CPUX_P		__BITS(17,16)
#define	 A100_PLL_CPUX_N		__BITS(15,8)
#define	 A100_PLL_CPUX_M		__BITS(1,0)

#define	A100_CPUX_CFG_REG		0x500
#define	 A100_CPUX_SEL			__BITS(26,24)
#define	  A100_CPUX_SEL_HOSC		0
#define	  A100_CPUX_SEL_LOSC		1
#define	  A100_CPUX_SEL_IOSC		2
#define	  A100_CPUX_SEL_PLL		3
#define	  A100_CPUX_SEL_PERIPH0		4
#define	 A100_CPUX_APB_DIV		__BITS(9,8)
#define	 A100_CPUX_AXI_DIV		__BITS(1,0)

#define	A100_HOSC_HZ			24000000
#define	A100_LOSC_HZ			32768
#define	A100_IOSC_HZ			16000000

/* PLL_CPUX output in Hz, or 0 when the PLL or its output is off. */
static u_int
sun50i_a100_pll_cpux_decode(uint32_t val)
{
	const uint32_t on = A100_PLL_CPUX_ENABLE | A100_PLL_CPUX_OUTPUT;

	if ((val & on) != on)
		return 0;

	const uint64_t n = __SHIFTOUT(val, A100_PLL_CPUX_N) + 1;
	const uint64_t m = __SHIFTOUT(val, A100_PLL_CPUX_M) + 1;
	const uint64_t rate = A100_HOSC_HZ * n /
	    (m << __SHIFTOUT(val, A100_PLL_CPUX_P));

	return rate > UINT_MAX ? 0 : (u_int)rate;
}

static const char *
sun50i_a100_cpux_source(uint32_t cfg)
{
	static const char * const names[] = {
		"hosc", "losc", "iosc", "pll_cpux", "pll_periph0"
	};
	const u_int sel = __SHIFTOUT(cfg, A100_CPUX_SEL);

	return sel <= A100_CPUX_SEL_PERIPH0 ? names[sel] : "reserved";
}

/* CPU clock in Hz from the two registers, or 0 when it is not known. */
static u_int
sun50i_a100_cpux_decode(uint32_t cfg, uint32_t pll, u_int periph0_hz)
{

	switch (__SHIFTOUT(cfg, A100_CPUX_SEL)) {
	case A100_CPUX_SEL_HOSC:
		return A100_HOSC_HZ;
	case A100_CPUX_SEL_LOSC:
		return A100_LOSC_HZ;
	case A100_CPUX_SEL_IOSC:
		return A100_IOSC_HZ;
	case A100_CPUX_SEL_PLL:
		return sun50i_a100_pll_cpux_decode(pll);
	case A100_CPUX_SEL_PERIPH0:
		return periph0_hz;
	default:
		return 0;
	}
}

#endif /* !_SUN50I_A100_CPUX_H */
