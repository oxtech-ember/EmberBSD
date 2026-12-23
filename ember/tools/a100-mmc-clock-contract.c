/* Origin: EmberBSD; execute production A100/A133 MMC clock callbacks. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int u_int;
typedef size_t bus_size_t;
struct clk { const char *name; u_int rate; };
struct sunxi_ccu_softc { uint32_t regs[0x1000 / 4]; };
struct sunxi_ccu_nm {
	bus_size_t reg;
	const char **parents;
	u_int nparents;
	uint32_t n, m, sel, enable, flags;
};
struct sunxi_ccu_clk {
	struct clk base;
	int type;
	union { struct sunxi_ccu_nm nm; } u;
	int (*enable)(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *, int);
	u_int (*get_rate)(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *);
	int (*set_rate)(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *, u_int);
	int (*set_parent)(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *,
	    const char *);
	const char *(*get_parent)(struct sunxi_ccu_softc *,
	    struct sunxi_ccu_clk *);
};
enum { SUNXI_CCU_NM = 1 };

#undef __BIT
#define __BIT(n) (UINT32_C(1) << (n))
#undef __BITS
#define __BITS(h, l) ((UINT32_MAX >> (31 - (h))) & (UINT32_MAX << (l)))
#undef __SHIFTOUT
#define __SHIFTOUT(v, mask) (((v) & (mask)) / ((mask) & -(mask)))
#undef __SHIFTIN
#define __SHIFTIN(v, mask) ((v) * ((mask) & -(mask)))
#undef __arraycount
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#define KASSERT(c) assert(c)
#define CCU_READ(sc, reg) ((sc)->regs[(reg) / 4])
#define CCU_WRITE(sc, reg, val) ((sc)->regs[(reg) / 4] = (val))
#define SMHC0_CLK_REG 0x830
#define SMHC1_CLK_REG 0x834
#define SMHC2_CLK_REG 0x838

static struct sunxi_ccu_softc ccu;
static struct clk parents[] = {
	{ "hosc", 24000000 },
	{ "pll_periph0_2x", 1200000000 },
	{ "pll_periph1_2x", 1200000000 },
};

static struct clk *clk_get_parent(struct clk *);
static u_int clk_get_rate(struct clk *clk) { return clk->rate; }

#include "nm-macro.h"
int sunxi_ccu_nm_enable(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *, int);
u_int sunxi_ccu_nm_get_rate(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *);
int sunxi_ccu_nm_set_rate(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *,
    u_int);
int sunxi_ccu_nm_set_parent(struct sunxi_ccu_softc *, struct sunxi_ccu_clk *,
    const char *);
const char *sunxi_ccu_nm_get_parent(struct sunxi_ccu_softc *,
    struct sunxi_ccu_clk *);
#include "mmc-clks.h"
#include "ccu-nm.h"

static struct clk *
clk_get_parent(struct clk *clk)
{
	const char *name = sunxi_ccu_nm_get_parent(&ccu,
	    (struct sunxi_ccu_clk *)clk);

	for (size_t i = 0; i < __arraycount(parents); i++)
		if (strcmp(parents[i].name, name) == 0)
			return &parents[i];
	return NULL;
}

/* The rate at the card side: the dividers and the fixed post-divider of 2. */
static u_int
hardware_rate(const struct sunxi_ccu_clk *clk)
{
	const uint32_t val = ccu.regs[clk->u.nm.reg / 4];
	const u_int parent = parents[__SHIFTOUT(val, clk->u.nm.sel)].rate;

	return parent / (1u << __SHIFTOUT(val, clk->u.nm.n)) /
	    (__SHIFTOUT(val, clk->u.nm.m) + 1) / 2;
}

int
main(void)
{
	static const u_int rates[] = { 400000, 25000000, 52000000, 104000000 };

	assert(__arraycount(mmc_clks) == 3);
	for (size_t i = 0; i < __arraycount(mmc_clks); i++) {
		struct sunxi_ccu_clk *clk = &mmc_clks[i];

		for (size_t r = 0; r < __arraycount(rates); r++) {
			assert(clk->set_rate(&ccu, clk, rates[r]) == 0);
			ccu.regs[clk->u.nm.reg / 4] |= clk->u.nm.enable;
			const u_int hw = hardware_rate(clk);
			assert(clk->get_rate(&ccu, clk) == hw);
			assert(hw <= rates[r]);
			/* The card must not run far below the request. */
			assert(hw > rates[r] / 100 * 90);
		}
	}
	puts("A100/A133 MMC clock production contract: PASS");
	return 0;
}
