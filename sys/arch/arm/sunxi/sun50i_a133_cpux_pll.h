/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _SUN50I_A133_CPUX_PLL_H
#define _SUN50I_A133_CPUX_PLL_H

/*
 * Origin: EmberBSD (AI-assisted); A133 CPU frequency change.
 * The sequence follows Linux ccu-sun50i-a100: run the CPU from PERIPH0
 * (600 MHz), retune PLL_CPUX, restart the lock detector, gate and ungate
 * the output, then return to the PLL.  The AXI and APB dividers keep the
 * values that the boot loader set.
 *
 * The caller owns the supply voltage.  It must already be sufficient for
 * the higher of the old and the new rate.  Vendor operating points at
 * 408 and 600 MHz use one voltage, so 600 MHz is safe at every one of them.
 */

#include <arm/sunxi/sun50i_a100_cpux.h>

#define	A133_CPUX_RATE_MIN	408000000
#define	A133_CPUX_RATE_MAX	1608000000
#define	A133_CPUX_PERIPH0_HZ	600000000
#define	A133_CPUX_LOCK_US	5000

static int
sun50i_a133_cpux_wait_lock(struct sunxi_ccu_softc *sc)
{
	u_int retry;

	for (retry = 0; retry < A133_CPUX_LOCK_US; retry++) {
		if (CCU_READ(sc, A100_PLL_CPUX_CTRL_REG) &
		    A100_PLL_CPUX_LOCK)
			return 0;
		delay(1);
	}
	return ETIMEDOUT;
}

static void
sun50i_a133_cpux_select(struct sunxi_ccu_softc *sc, u_int sel)
{
	uint32_t cfg;

	cfg = CCU_READ(sc, A100_CPUX_CFG_REG);
	cfg &= ~A100_CPUX_SEL;
	cfg |= __SHIFTIN(sel, A100_CPUX_SEL);
	CCU_WRITE(sc, A100_CPUX_CFG_REG, cfg);
	delay(1);
}

/*
 * Change the CPU rate.  On an error after the first write the CPU stays on
 * PERIPH0 at 600 MHz.
 */
static int
sun50i_a133_cpux_set_rate(struct sunxi_ccu_softc *sc, u_int rate,
    u_int periph0_hz)
{
	uint32_t cfg, pll, val;
	u_int sel;
	int error;

	if (rate < A133_CPUX_RATE_MIN || rate > A133_CPUX_RATE_MAX ||
	    rate % A100_HOSC_HZ != 0)
		return EINVAL;
	if (periph0_hz != A133_CPUX_PERIPH0_HZ)
		return EOPNOTSUPP;

	cfg = CCU_READ(sc, A100_CPUX_CFG_REG);
	pll = CCU_READ(sc, A100_PLL_CPUX_CTRL_REG);
	sel = __SHIFTOUT(cfg, A100_CPUX_SEL);
	/* Other sources imply a boot state that this driver does not know. */
	if (sel != A100_CPUX_SEL_PLL && sel != A100_CPUX_SEL_PERIPH0)
		return EOPNOTSUPP;
	if (sel == A100_CPUX_SEL_PLL &&
	    sun50i_a100_pll_cpux_decode(pll) == rate)
		return 0;
	if ((pll & A100_PLL_CPUX_ENABLE) == 0)
		return EOPNOTSUPP;

	sun50i_a133_cpux_select(sc, A100_CPUX_SEL_PERIPH0);
	if (__SHIFTOUT(CCU_READ(sc, A100_CPUX_CFG_REG), A100_CPUX_SEL) !=
	    A100_CPUX_SEL_PERIPH0)
		return EIO;

	CCU_WRITE(sc, A100_PLL_CPUX_CTRL_REG,
	    pll & ~A100_PLL_CPUX_LOCK_ENABLE);
	val = pll & ~(A100_PLL_CPUX_LOCK_ENABLE | A100_PLL_CPUX_LOCK |
	    A100_PLL_CPUX_P | A100_PLL_CPUX_N | A100_PLL_CPUX_M);
	val |= __SHIFTIN(rate / A100_HOSC_HZ - 1, A100_PLL_CPUX_N);
	val |= A100_PLL_CPUX_OUTPUT;
	CCU_WRITE(sc, A100_PLL_CPUX_CTRL_REG, val);
	val |= A100_PLL_CPUX_LOCK_ENABLE;
	CCU_WRITE(sc, A100_PLL_CPUX_CTRL_REG, val);
	error = sun50i_a133_cpux_wait_lock(sc);
	if (error != 0)
		return error;

	CCU_WRITE(sc, A100_PLL_CPUX_CTRL_REG, val & ~A100_PLL_CPUX_OUTPUT);
	delay(1);
	CCU_WRITE(sc, A100_PLL_CPUX_CTRL_REG, val);
	error = sun50i_a133_cpux_wait_lock(sc);
	if (error != 0)
		return error;
	delay(20);
	if (sun50i_a100_pll_cpux_decode(
	    CCU_READ(sc, A100_PLL_CPUX_CTRL_REG)) != rate)
		return EIO;

	sun50i_a133_cpux_select(sc, A100_CPUX_SEL_PLL);
	return 0;
}

#endif /* !_SUN50I_A133_CPUX_PLL_H */
