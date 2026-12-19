/*-
 * Copyright (c) 2026 EmberBSD contributors
 * All rights reserved.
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 * AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/*
 * A733 timer 0. Register layout and stop delay from the Xunlong BSP
 * (bsp/drivers/timer/timer-sun50i.c). The architectural timer owns time.
 */
#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include "opt_multiprocessor.h"

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/clockintr.h>
#include <sys/cpu.h>
#include <sys/device.h>
#include <sys/evcnt.h>
#include <sys/intr.h>
#include <sys/ipi.h>
#include <sys/systm.h>

#include <dev/fdt/fdtvar.h>
#include <arm/fdt/arm_fdtvar.h>

#if defined(CLOCKINTR) && defined(MULTIPROCESSOR)

#define	TMR_IRQ_EN	0x00
#define	TMR_IRQ_STA	0x04
#define	TMR_IRQ0	__BIT(0)
#define	TMR0_CTRL	0x20
#define	TMR_ONESHOT	__BIT(7)
#define	TMR_RELOAD	__BIT(1)
#define	TMR_EN		__BIT(0)
#define	TMR0_LOW	0x24
#define	TMR0_HIGH	0x2c

struct sunxi_wake_softc {
	bus_space_tag_t sc_bst;
	bus_space_handle_t sc_bsh;
	struct clockintr_wakeup sc_wakeup;
	struct evcnt sc_fired;
	int sc_phandle;
	void *sc_ih;
	u_int sc_rate;
	bool sc_test;
};

#define	RD4(sc, reg) bus_space_read_4((sc)->sc_bst, (sc)->sc_bsh, (reg))
#define	WR4(sc, reg, v) bus_space_write_4((sc)->sc_bst, (sc)->sc_bsh, (reg), (v))

static int
sunxi_wake_match(device_t parent, cfdata_t cf, void *aux)
{
	static const struct device_compatible_entry compat[] = {
		{ .compat = "allwinner,sun60i-a733-timer" },
		DEVICE_COMPAT_EOL
	};
	struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat);
}

static void
sunxi_wake_program(void *cookie, uint64_t ns)
{
	struct sunxi_wake_softc * const sc = cookie;

	if (ns == 0) {
		WR4(sc, TMR0_CTRL, 0);
		/* Wait for at least two source clock cycles after stop. */
		delay(1);
		if (RD4(sc, TMR_IRQ_STA) & TMR_IRQ0) {
			WR4(sc, TMR_IRQ_STA, TMR_IRQ0);
			sc->sc_fired.ev_count++;
		}
		return;
	}

	const uint64_t cycles = clockintr_ns2cycles(ns, sc->sc_rate);
	WR4(sc, TMR0_LOW, (uint32_t)cycles);
	WR4(sc, TMR0_HIGH, cycles >> 32);
	WR4(sc, TMR0_CTRL, TMR_ONESHOT | TMR_RELOAD | TMR_EN);
}

static int
sunxi_wake_intr(void *arg)
{
	struct sunxi_wake_softc * const sc = arg;

	if ((RD4(sc, TMR_IRQ_STA) & TMR_IRQ0) == 0)
		return 0;
	WR4(sc, TMR_IRQ_STA, TMR_IRQ0);
	if (sc->sc_test) {
		sc->sc_test = false;
		if (CPU_IS_PRIMARY(curcpu()))
			clockintr_wakeup_register(&sc->sc_wakeup);
	} else if (!CPU_IS_PRIMARY(curcpu())) {
		/* The administrator can move an SPI after attachment. */
		cpu_ipi(cpu_lookup(0));
	}
	return 1;
}

static void
sunxi_wake_init(device_t self)
{
	struct sunxi_wake_softc * const sc = device_private(self);

	if (arm_fdt_intr_distribute(sc->sc_phandle, 0, sc->sc_ih) != 0) {
		fdtbus_intr_disestablish(sc->sc_phandle, sc->sc_ih);
		aprint_error_dev(self, "cannot route timer interrupt\n");
		return;
	}
	/* Qualify the interrupt before the primary can stop its timer. */
	sc->sc_test = true;
	fdtbus_intr_unmask(sc->sc_phandle, sc->sc_ih);
	WR4(sc, TMR_IRQ_EN, RD4(sc, TMR_IRQ_EN) | TMR_IRQ0);
	sunxi_wake_program(sc, 1000000);
}

static void
sunxi_wake_attach(device_t parent, device_t self, void *aux)
{
	struct sunxi_wake_softc * const sc = device_private(self);
	struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	struct fdtbus_reset *rst;
	struct clk *bus, *timer;
	bus_addr_t addr;
	bus_size_t size;

	sc->sc_phandle = phandle;
	sc->sc_bst = faa->faa_bst;
	aprint_naive("\n");
	aprint_normal(": wake timer\n");
	rst = fdtbus_reset_get_index(phandle, 0);
	bus = fdtbus_clock_get(phandle, "bus");
	timer = fdtbus_clock_get(phandle, "timer0");
	if (rst == NULL || bus == NULL || timer == NULL ||
	    fdtbus_get_reg(phandle, 0, &addr, &size) != 0 ||
	    size < TMR0_HIGH + 4 || fdtbus_reset_deassert(rst) != 0 ||
	    clk_enable(bus) != 0 || clk_enable(timer) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_bsh) != 0) {
		aprint_error_dev(self, "cannot start timer\n");
		return;
	}
	fdtbus_reset_put(rst);
	sc->sc_rate = clk_get_rate(timer);
	if (sc->sc_rate < 3000000 || (RD4(sc, TMR0_CTRL) & TMR_EN) ||
	    (RD4(sc, TMR_IRQ_EN) & TMR_IRQ0)) {
		aprint_error_dev(self, "timer busy or unsupported clock (%u Hz)\n",
		    sc->sc_rate);
		return;
	}
	WR4(sc, TMR_IRQ_STA, TMR_IRQ0);
	sc->sc_ih = fdtbus_intr_establish_xname(phandle, 0, IPL_CLOCK,
	    FDT_INTR_MPSAFE | FDT_INTR_EXCLUSIVE_MASKED, sunxi_wake_intr,
	    sc, device_xname(self));
	if (sc->sc_ih == NULL) {
		aprint_error_dev(self, "cannot establish interrupt\n");
		return;
	}
	aprint_verbose_dev(self, "timer 0 at %u Hz\n", sc->sc_rate);
	sc->sc_wakeup.cw_cookie = sc;
	sc->sc_wakeup.cw_program = sunxi_wake_program;
	evcnt_attach_dynamic(&sc->sc_fired, EVCNT_TYPE_MISC, NULL,
	    device_xname(self), "wake timer");
	config_interrupts(self, sunxi_wake_init);
}

CFATTACH_DECL_NEW(sunxi_wake, sizeof(struct sunxi_wake_softc),
    sunxi_wake_match, sunxi_wake_attach, NULL, NULL);

#else
/* A derived kernel can omit either prerequisite. */
static int
sunxi_wake_match(device_t parent, cfdata_t cf, void *aux)
{

	return 0;
}

CFATTACH_DECL_NEW(sunxi_wake, 0, sunxi_wake_match, NULL, NULL, NULL);
#endif
