/* $NetBSD: dwcwdt_fdt.c,v 1.6 2023/04/16 16:51:38 jmcneill Exp $ */

/*-
 * Copyright (c) 2018, 2023 Jared McNeill <jmcneill@invisible.ca>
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

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: dwcwdt_fdt.c,v 1.6 2023/04/16 16:51:38 jmcneill Exp $");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/intr.h>
#include <sys/systm.h>
#include <sys/mutex.h>
#include <sys/wdog.h>

#include <dev/sysmon/sysmonvar.h>
#include <dev/ic/dwc_wdt_var.h>

#include <dev/fdt/fdtvar.h>

#define	DWCWDT_CR		0x00
#define	 DWCWDT_CR_WDT_EN	__BIT(0)

struct dwcwdt_fdt_softc {
	struct dwcwdt_softc	sc_dwc;
	struct fdtbus_reset	*sc_rst[2];
};

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "snps,dw-wdt" },
	DEVICE_COMPAT_EOL
};

static int
dwcwdt_fdt_reset(struct dwcwdt_fdt_softc *fsc)
{
	for (size_t i = 0; i < __arraycount(fsc->sc_rst); i++) {
		if (fsc->sc_rst[i] != NULL &&
		    fdtbus_reset_assert(fsc->sc_rst[i]) != 0)
			return EIO;
	}
	for (size_t i = 0; i < __arraycount(fsc->sc_rst); i++) {
		if (fsc->sc_rst[i] != NULL &&
		    fdtbus_reset_deassert(fsc->sc_rst[i]) != 0)
			return EIO;
	}
	return 0;
}

static int
dwcwdt_fdt_disarm(struct dwcwdt_softc *sc)
{
	return dwcwdt_fdt_reset((struct dwcwdt_fdt_softc *)sc);
}

static int
dwcwdt_fdt_match(device_t parent, cfdata_t cf, void *aux)
{
	struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
dwcwdt_fdt_attach(device_t parent, device_t self, void *aux)
{
	struct dwcwdt_fdt_softc * const fsc = device_private(self);
	struct dwcwdt_softc * const sc = &fsc->sc_dwc;
	struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	struct clk *clk, *pclk;
	bus_addr_t addr;
	bus_size_t size;
	const bool trial = OF_getproplen(OF_finddevice("/chosen"),
	    "emberbsd,trial-watchdog") == 0;

	if (fdtbus_get_reg(phandle, 0, &addr, &size) != 0) {
		aprint_error(": couldn't get registers\n");
		return;
	}

	clk = fdtbus_clock_get_index(phandle, 0);
	if (clk == NULL || clk_enable(clk) != 0) {
		aprint_error(": couldn't enable clock\n");
		return;
	}
	pclk = fdtbus_clock_get_index(phandle, 1);
	if (pclk != NULL && clk_enable(pclk) != 0) {
		aprint_error(": couldn't enable bus clock\n");
		return;
	}
	fsc->sc_rst[0] = fdtbus_reset_get_index(phandle, 0);
	fsc->sc_rst[1] = fdtbus_reset_get_index(phandle, 1);
	if (!trial && dwcwdt_fdt_reset(fsc) != 0) {
		aprint_error(": couldn't reset watchdog\n");
		return;
	}

	sc->sc_dev = self;
	sc->sc_bst = faa->faa_bst;
	if (bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_bsh) != 0) {
		aprint_error(": couldn't map registers\n");
		return;
	}
	sc->sc_clkrate = clk_get_rate(clk);
	if (fsc->sc_rst[0] != NULL)
		sc->sc_disarm = dwcwdt_fdt_disarm;

	aprint_naive("\n");
	aprint_normal(": DesignWare Watchdog Timer\n");

	dwcwdt_init(sc);

	if (trial) {
		uint32_t cr = bus_space_read_4(sc->sc_bst, sc->sc_bsh, DWCWDT_CR);
		if ((cr & DWCWDT_CR_WDT_EN) == 0 ||
		    sysmon_wdog_boot_handoff(&sc->sc_smw) != 0)
			aprint_error_dev(self, "trial watchdog handoff failed\n");
	}
}

CFATTACH_DECL_NEW(dwcwdt_fdt, sizeof(struct dwcwdt_fdt_softc),
	dwcwdt_fdt_match, dwcwdt_fdt_attach, NULL, NULL);
