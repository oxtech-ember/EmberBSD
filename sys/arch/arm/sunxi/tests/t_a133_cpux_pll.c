/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD; checks for the A133 CPU frequency change sequence. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>

typedef unsigned int u_int;
/* A BSD host already has these macros from <sys/cdefs.h>. */
#undef __BIT
#define __BIT(n) (UINT32_C(1) << (n))
#undef __BITS
#define __BITS(h, l) ((UINT32_MAX >> (31 - (h))) & (UINT32_MAX << (l)))
#undef __SHIFTOUT
#define __SHIFTOUT(v, m) (((v) & (m)) / ((m) & (0U - (m))))
#undef __SHIFTIN
#define __SHIFTIN(v, m) ((v) * ((m) & (0U - (m))))

/* The model of the two CCU registers that the sequence may touch. */
struct sunxi_ccu_softc {
	uint32_t cfg, pll;
	u_int lock_after;	/* reads before lock; 0: never */
	u_int pending;		/* reads since the detector restarted */
	u_int writes, elapsed_us, relocks;
};

static uint32_t read_reg(struct sunxi_ccu_softc *, unsigned);
static void write_reg(struct sunxi_ccu_softc *, unsigned, uint32_t);
static struct sunxi_ccu_softc *current;

static void
delay(u_int us)
{

	current->elapsed_us += us;
}

#define CCU_READ(sc, reg) read_reg((sc), (reg))
#define CCU_WRITE(sc, reg, v) write_reg((sc), (reg), (v))

#include "../sun50i_a133_cpux_pll.h"

static uint32_t
read_reg(struct sunxi_ccu_softc *sc, unsigned reg)
{

	if (reg == A100_CPUX_CFG_REG)
		return sc->cfg;
	assert(reg == A100_PLL_CPUX_CTRL_REG);
	if ((sc->pll & A100_PLL_CPUX_LOCK_ENABLE) != 0 &&
	    (sc->pll & A100_PLL_CPUX_OUTPUT) != 0 &&
	    (sc->pll & A100_PLL_CPUX_LOCK) == 0 && sc->lock_after != 0 &&
	    ++sc->pending >= sc->lock_after)
		sc->pll |= A100_PLL_CPUX_LOCK;
	return sc->pll;
}

static void
write_reg(struct sunxi_ccu_softc *sc, unsigned reg, uint32_t v)
{
	const u_int sel = __SHIFTOUT(sc->cfg, A100_CPUX_SEL);

	sc->writes++;
	if (reg == A100_CPUX_CFG_REG) {
		/* Only the source field may change. */
		assert(((v ^ sc->cfg) & ~A100_CPUX_SEL) == 0);
		/* The CPU must never move to an unlocked PLL. */
		if (__SHIFTOUT(v, A100_CPUX_SEL) == A100_CPUX_SEL_PLL)
			assert((sc->pll & A100_PLL_CPUX_LOCK) != 0);
		sc->cfg = v;
		return;
	}
	assert(reg == A100_PLL_CPUX_CTRL_REG);
	/* The PLL must never change while it clocks the CPU. */
	assert(sel == A100_CPUX_SEL_PERIPH0);
	assert((v & A100_PLL_CPUX_ENABLE) != 0);
	if (((v ^ sc->pll) & (A100_PLL_CPUX_N | A100_PLL_CPUX_P |
	    A100_PLL_CPUX_M)) != 0)
		assert((sc->pll & A100_PLL_CPUX_LOCK_ENABLE) == 0);
	if (((v ^ sc->pll) & (A100_PLL_CPUX_N | A100_PLL_CPUX_OUTPUT |
	    A100_PLL_CPUX_LOCK_ENABLE)) != 0) {
		sc->pll &= ~A100_PLL_CPUX_LOCK;
		sc->pending = 0;
		sc->relocks++;
	}
	sc->pll = (v & ~A100_PLL_CPUX_LOCK) | (sc->pll & A100_PLL_CPUX_LOCK);
}

/* Boot state: CPU on the PLL at 1008 MHz, AXI and APB dividers set. */
static struct sunxi_ccu_softc
boot(u_int lock_after)
{
	struct sunxi_ccu_softc sc = {
		.cfg = (3U << 24) | 0x301,
		.pll = __BIT(31) | __BIT(29) | __BIT(28) | __BIT(27) |
		    (41U << 8),
		.lock_after = lock_after,
	};
	return sc;
}

int
main(void)
{
	struct sunxi_ccu_softc sc;

	current = &sc;

	/* Up and down, with the source and dividers kept. */
	sc = boot(3);
	assert(sun50i_a133_cpux_set_rate(&sc, 1416000000, 600000000) == 0);
	assert(sun50i_a100_pll_cpux_decode(sc.pll) == 1416000000);
	assert(sc.cfg == ((3U << 24) | 0x301));
	assert((sc.pll & A100_PLL_CPUX_LOCK) != 0);
	assert(sun50i_a133_cpux_set_rate(&sc, 408000000, 600000000) == 0);
	assert(sun50i_a100_pll_cpux_decode(sc.pll) == 408000000);
	assert(__SHIFTOUT(sc.cfg, A100_CPUX_SEL) == A100_CPUX_SEL_PLL);

	/* The same rate writes nothing. */
	sc = boot(3);
	assert(sun50i_a133_cpux_set_rate(&sc, 1008000000, 600000000) == 0);
	assert(sc.writes == 0);

	/* No lock: the CPU stays on the 600 MHz source. */
	sc = boot(0);
	assert(sun50i_a133_cpux_set_rate(&sc, 1200000000, 600000000) ==
	    ETIMEDOUT);
	assert(__SHIFTOUT(sc.cfg, A100_CPUX_SEL) == A100_CPUX_SEL_PERIPH0);
	assert(sc.elapsed_us >= A133_CPUX_LOCK_US);

	/* A later request from PERIPH0 recovers. */
	sc.lock_after = 3;
	assert(sun50i_a133_cpux_set_rate(&sc, 1200000000, 600000000) == 0);
	assert(__SHIFTOUT(sc.cfg, A100_CPUX_SEL) == A100_CPUX_SEL_PLL);

	/* Rejected requests write nothing. */
	sc = boot(3);
	assert(sun50i_a133_cpux_set_rate(&sc, 1010000000, 600000000) == EINVAL);
	assert(sun50i_a133_cpux_set_rate(&sc, 384000000, 600000000) == EINVAL);
	assert(sun50i_a133_cpux_set_rate(&sc, 1632000000, 600000000) == EINVAL);
	assert(sun50i_a133_cpux_set_rate(&sc, 1200000000, 1200000000) ==
	    EOPNOTSUPP);
	sc.cfg = 0x301;		/* running from the oscillator */
	assert(sun50i_a133_cpux_set_rate(&sc, 1200000000, 600000000) ==
	    EOPNOTSUPP);
	sc = boot(3);
	sc.pll &= ~A100_PLL_CPUX_ENABLE;
	assert(sun50i_a133_cpux_set_rate(&sc, 1200000000, 600000000) ==
	    EOPNOTSUPP);
	assert(sc.writes == 0);

	puts("PASS: A133 CPU PLL change sequence");
	return 0;
}
