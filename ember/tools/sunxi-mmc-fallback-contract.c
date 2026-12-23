/* Origin: EmberBSD; the production bus clock limit after a data error. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef unsigned int u_int;
typedef void *sdmmc_chipset_handle_t;
#undef __BIT
#define __BIT(n) (UINT32_C(1) << (n))
#undef __BITS
#define __BITS(h, l) ((UINT32_MAX >> (31 - (h))) & (UINT32_MAX << (l)))
#undef __SHIFTIN
#define __SHIFTIN(v, mask) ((v) * ((mask) & -(mask)))
#include <arm/sunxi/sunxi_mmc.h>

struct sunxi_mmc_config { u_int flags; };
#define SUNXI_MMC_FLAG_CALIB_REG 0x01
#define SUNXI_MMC_FLAG_NEW_TIMINGS 0x02
#define SUNXI_MMC_FLAG_MASK_DATA0 0x04
struct sunxi_mmc_softc {
	void *sc_dev;
	const struct sunxi_mmc_config *sc_config;
	int sc_mmc_width;
	u_int sc_max_frequency;
	int sc_freq;
	bool sc_ddr;
};

static uint32_t regs[0x200 / 4];
static int set_freq;
static bool set_ddr;
#define MMC_READ(sc, reg) (regs[(reg) / 4])
#define MMC_WRITE(sc, reg, val) (regs[(reg) / 4] = (val))
#define device_printf(...) ((void)0)
static int sunxi_mmc_update_clock(struct sunxi_mmc_softc *sc) { return 0; }
static int
sunxi_mmc_set_clock(struct sunxi_mmc_softc *sc, u_int freq, bool ddr, bool dbl)
{
	set_freq = freq;
	set_ddr = ddr;
	return freq * 1000 > sc->sc_max_frequency;
}

#include "driver.h"

int
main(void)
{
	static const struct sunxi_mmc_config config = {
		SUNXI_MMC_FLAG_NEW_TIMINGS | SUNXI_MMC_FLAG_CALIB_REG
	};
	struct sunxi_mmc_softc sc = {
		.sc_config = &config,
		.sc_mmc_width = 8,
		.sc_max_frequency = 52000000,
	};

	assert(sunxi_mmc_bus_clock(&sc, 52000, true) == 0);
	assert(set_freq == 52000 && set_ddr);

	/* A data error limits the bus and keeps the data rate mode. */
	sunxi_mmc_fall_back(&sc);
	assert(set_freq == SUNXI_MMC_SAFE_KHZ && set_ddr);

	/* The limit stays for later requests. */
	assert(sunxi_mmc_bus_clock(&sc, 52000, false) == 0);
	assert(set_freq == SUNXI_MMC_SAFE_KHZ && !set_ddr);

	/* A slow bus has nothing to fall back to. */
	sc.sc_max_frequency = 52000000;
	assert(sunxi_mmc_bus_clock(&sc, 400, false) == 0);
	set_freq = 0;
	sunxi_mmc_fall_back(&sc);
	assert(set_freq == 0 && sc.sc_max_frequency == 52000000);

	puts("sunxi MMC fallback contract: PASS");
	return 0;
}
