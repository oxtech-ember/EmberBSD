/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 EmberBSD contributors.
 */

/*
 * ESP32-S31 processor clock for cpufreqdt(4).  The boot loader starts the
 * 320 MHz PLL.  The clocks of the memory and of the buses come from the
 * processor clock, so each rate has its own dividers.  The rates, the dividers
 * and the order: ESP-IDF commit d445e947156f276dfe0db5804e4edf6ae90fe6fb,
 * esp_hw_support/port/esp32s31/rtc_clk.c (Apache-2.0).
 *
 * The system timer and the serial port run from the crystal.
 */

#include <sys/cdefs.h>
__RCSID("$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/systm.h>

#include <dev/clk/clk_backend.h>
#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>

#define	CPUCLK_SOURCE		0x00
#define	 CPUCLK_SOURCE_MASK	__BITS(1, 0)
#define	 CPUCLK_SOURCE_PLL	1
#define	CPUCLK_CPU_DIV		0x04
#define	 CPUCLK_CPU_DIV_MASK	__BITS(7, 0)
#define	CPUCLK_MEM_DIV		0x08
#define	CPUCLK_SYS_DIV		0x0c
#define	CPUCLK_APB_DIV		0x10
#define	CPUCLK_UPDATE		0x14
#define	 CPUCLK_UPDATE_START	__BIT(0)

#define	CPUCLK_PLL_HZ		320000000

/*
 * The limits are 160 MHz for the memory, 107 MHz for the system bus and 54 MHz
 * for the peripheral bus.  The 40 MHz of the crystal are not here: nobody has
 * tested the radio with them.
 */
static const struct cpuclk_rate {
	uint8_t		cpu, mem, sys, apb;
} cpuclk_rates[] = {
	{ 1, 2, 3, 2 },			/* 320, 160, 107, 53 MHz */
	{ 2, 1, 2, 2 },			/* 160, 160,  80, 40 MHz */
	{ 4, 1, 1, 2 },			/*  80,  80,  80, 40 MHz */
};

/*
 * After a reset most units have a clock.  ESP-IDF stops the clocks when it
 * starts, and each driver starts its own again: esp_hal_clock/esp32s31/include/
 * hal/clk_gate_ll.h and esp_hw_support/port/esp32s31/esp_clk_tree.c.  Stop only
 * the units that no driver here uses.
 */
static const struct {
	uint16_t	reg;
	uint32_t	bits;
} cpuclk_unused[] = {
	{ 0x024, __BITS(1, 0) },		/* instruction trace */
	{ 0x048, __BIT(4) | __BIT(0) },		/* bus monitors */
	{ 0x058, 0x415544 },			/* crypto, but not AES */
	{ 0x05c, __BIT(2) | __BIT(0) },		/* key manager */
	{ 0x080, __BIT(0) },			/* DMA of the registers */
	{ 0x08c, __BIT(7) | __BITS(1, 0) },	/* serial ports 1 to 3 */
	{ 0x090, __BIT(7) | __BITS(1, 0) },
	{ 0x094, __BIT(7) | __BITS(1, 0) },
	{ 0x0a8, __BIT(6) },			/* event matrix */
	{ 0x114, 0x921 },			/* timer groups */
	{ 0x11c, 0x921 },
	{ 0x17c, __BIT(8) },			/* PLL / 2: 240 MHz */
	{ 0x184, __BIT(8) },			/* 120 MHz */
	{ 0x188, __BIT(10) | __BIT(8) },	/* 80 MHz */
	{ 0x18c, __BIT(8) },			/* 60 MHz */
	{ 0x190, __BIT(8) },			/* 20 MHz */
	{ 0x194, __BIT(8) },			/* 50 MHz */
	{ 0x198, __BIT(8) },			/* 25 MHz */
	{ 0x1b0, __BIT(0) },			/* sample rate converter */
};

struct espcpuclk_softc {
	struct syscon		*sc_syscon;
	struct clk_domain	sc_clkdom;
	struct clk		sc_clk;
};

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "espressif,esp32s31-cpu-clock" },
	DEVICE_COMPAT_EOL
};

static struct clk *
espcpuclk_get(void *priv, const char *name)
{
	struct espcpuclk_softc * const sc = priv;

	return strcmp(name, sc->sc_clk.name) == 0 ? &sc->sc_clk : NULL;
}

static void
espcpuclk_put(void *priv, struct clk *clk)
{
}

static u_int
espcpuclk_get_rate(void *priv, struct clk *clk)
{
	struct espcpuclk_softc * const sc = priv;

	syscon_lock(sc->sc_syscon);
	const uint32_t source = syscon_read_4(sc->sc_syscon, CPUCLK_SOURCE);
	const uint32_t div = syscon_read_4(sc->sc_syscon, CPUCLK_CPU_DIV);
	syscon_unlock(sc->sc_syscon);

	return (source & CPUCLK_SOURCE_MASK) != CPUCLK_SOURCE_PLL ? 0 :
	    CPUCLK_PLL_HZ / ((div & CPUCLK_CPU_DIV_MASK) + 1);
}

static int
espcpuclk_set_rate(void *priv, struct clk *clk, u_int rate)
{
	struct espcpuclk_softc * const sc = priv;
	const struct cpuclk_rate *r = cpuclk_rates;
	u_int guard = 100000;

	while (rate != CPUCLK_PLL_HZ / r->cpu)
		if (++r == cpuclk_rates + __arraycount(cpuclk_rates))
			return EINVAL;

	/* The update starts all dividers together. */
	const int s = splhigh();
	syscon_lock(sc->sc_syscon);
	syscon_write_4(sc->sc_syscon, CPUCLK_CPU_DIV, r->cpu - 1);
	syscon_write_4(sc->sc_syscon, CPUCLK_MEM_DIV, r->mem - 1);
	syscon_write_4(sc->sc_syscon, CPUCLK_SYS_DIV, r->sys - 1);
	syscon_write_4(sc->sc_syscon, CPUCLK_APB_DIV, r->apb - 1);
	syscon_write_4(sc->sc_syscon, CPUCLK_UPDATE, CPUCLK_UPDATE_START);
	while ((syscon_read_4(sc->sc_syscon, CPUCLK_UPDATE) &
	    CPUCLK_UPDATE_START) != 0 && --guard != 0)
		continue;
	syscon_unlock(sc->sc_syscon);
	splx(s);

	return guard != 0 ? 0 : ETIMEDOUT;
}

static const struct clk_funcs espcpuclk_clk_funcs = {
	.get = espcpuclk_get,
	.put = espcpuclk_put,
	.get_rate = espcpuclk_get_rate,
	.set_rate = espcpuclk_set_rate,
};

static struct clk *
espcpuclk_decode(device_t dev, int phandle, const void *data, size_t len)
{
	struct espcpuclk_softc * const sc = device_private(dev);

	return len == 0 ? &sc->sc_clk : NULL;
}

static const struct fdtbus_clock_controller_func espcpuclk_fdt_funcs = {
	.decode = espcpuclk_decode,
};

static void
espcpuclk_stop_unused(struct espcpuclk_softc *sc)
{

	syscon_lock(sc->sc_syscon);
	for (size_t i = 0; i < __arraycount(cpuclk_unused); i++)
		syscon_write_4(sc->sc_syscon, cpuclk_unused[i].reg,
		    syscon_read_4(sc->sc_syscon, cpuclk_unused[i].reg) &
		    ~cpuclk_unused[i].bits);
	syscon_unlock(sc->sc_syscon);
}

static int
espcpuclk_match(device_t parent, cfdata_t cf, void *aux)
{
	const struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
espcpuclk_attach(device_t parent, device_t self, void *aux)
{
	struct espcpuclk_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;

	sc->sc_syscon = fdtbus_syscon_acquire(faa->faa_phandle,
	    "espressif,syscon");
	if (sc->sc_syscon == NULL) {
		aprint_error(": couldn't get the clock controller\n");
		return;
	}
	const u_int rate = espcpuclk_get_rate(sc, NULL);
	if (rate == 0) {
		aprint_error(": the processor does not run from the PLL\n");
		return;
	}

	espcpuclk_stop_unused(sc);

	sc->sc_clkdom.name = device_xname(self);
	sc->sc_clkdom.funcs = &espcpuclk_clk_funcs;
	sc->sc_clkdom.priv = sc;
	sc->sc_clk.domain = &sc->sc_clkdom;
	sc->sc_clk.name = "cpu";
	clk_attach(&sc->sc_clk);

	aprint_naive("\n");
	aprint_normal(": processor clock, %u MHz\n", rate / 1000000);

	fdtbus_register_clock_controller(self, faa->faa_phandle,
	    &espcpuclk_fdt_funcs);
}

CFATTACH_DECL_NEW(espcpuclk, sizeof(struct espcpuclk_softc),
    espcpuclk_match, espcpuclk_attach, NULL, NULL);
