/*-
 * Copyright (c) 2026 The NetBSD Foundation, Inc.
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
 * ESP32-S31 interrupt routing: the interrupt matrix and the CLIC.
 *
 * Every peripheral drives a fixed source line into the matrix; a register
 * per source names the CLIC slot it is routed to.  The firmware delegates
 * slots 16-47 to supervisor mode.  A slot reaches the kernel as an
 * interrupt whose code is the slot number, so the local interrupt
 * controller dispatches it; this driver hands out slots, programs the
 * route and masks a slot through its CLIC enable byte.
 *
 * There are more devices than slots.  When only the slots for exclusive users
 * are free, sources of device tree nodes with the same level share slots.  Then the handler of a
 * source runs only while the matrix shows this source.  The Wi-Fi driver masks
 * its slots itself, so it does not share them.
 *
 * The device tree gives the matrix and the CLIC a node each.  The driver
 * attaches to the matrix, which the peripherals name as their interrupt
 * parent, and maps the CLIC bank itself.
 */

#include "opt_riscv_clic.h"

#include <sys/cdefs.h>
__RCSID("$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/intr.h>
#include <sys/kmem.h>
#include <sys/systm.h>

#include <dev/fdt/fdtvar.h>

#include <machine/machdep.h>

#include <riscv/espressif/esp_intmtx.h>
#include <riscv/espressif/esp_rom.h>

/* One 32-bit register per source; the low six bits are the CLIC slot. */
#define	INTMTX_SOURCE(src)	((src) * 4)
#define	INTMTX_NSOURCES		128
/*
 * One bit per source: 1 while the source line is active.  The ESP-IDF header
 * says the opposite, but the registers are 0 on a board at rest.
 */
#define	INTMTX_STATUS(src)	(0x2a8 + (src) / 32 * 4)

/* CLIC supervisor bank: four bytes per slot. */
#define	CLIC_INTIP(slot)	(0x1000 + (slot) * 4 + 0)
#define	CLIC_INTIE(slot)	(0x1000 + (slot) * 4 + 1)
#define	CLIC_INTATTR(slot)	(0x1000 + (slot) * 4 + 2)
#define	CLIC_INTCTL(slot)	(0x1000 + (slot) * 4 + 3)
#define	 CLIC_ATTR_TRIG		__BITS(2, 1)	/* zero: level */
#define	 CLIC_CTL_MAX		0xe0

/* The kernel takes interrupt codes up to 31. */
#define	CLIC_SLOT_FIRST		16
#define	CLIC_SLOT_LAST		31
/*
 * Slots that wait for users that cannot share: the Wi-Fi driver takes two, and
 * the system timer, which has a level of its own, one.
 */
#define	CLIC_RESERVED		3

struct espintmtx_softc {
	device_t		sc_dev;
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_mtx_bsh;
	bus_space_handle_t	sc_clic_bsh;
	uint32_t		sc_slots;	/* slots in use */
	uint32_t		sc_off;		/* slots a driver holds masked */
	uint8_t			sc_slot[INTMTX_NSOURCES];
	/* Number of sources and level of a slot that others can share. */
	uint8_t			sc_sharers[CLIC_SLOT_LAST + 1];
	int			sc_ipl[CLIC_SLOT_LAST + 1];
};

struct espintmtx_handler {
	u_int			ih_src;
	int			(*ih_func)(void *);
	void			*ih_arg;
};

static struct espintmtx_softc *espintmtx_sc;

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "esp,esp32s31-intmtx" },
	DEVICE_COMPAT_EOL
};

static void
espintmtx_mask(u_int slot, bool masked)
{
	struct espintmtx_softc * const sc = espintmtx_sc;

	if (!masked && (sc->sc_off & __BIT(slot)) != 0)
		return;
	bus_space_write_1(sc->sc_bst, sc->sc_clic_bsh, CLIC_INTIE(slot),
	    masked ? 0 : 1);
}

/*
 * Return a free slot, or the best one to share, or 0.  The order in which the
 * drivers start is not fixed, so sharing starts before the last free slot.
 */
static u_int
espintmtx_find_slot(const struct espintmtx_softc *sc, int ipl, bool share)
{
	u_int best = 0, empty = 0, nempty = 0;

	for (u_int slot = CLIC_SLOT_FIRST; slot <= CLIC_SLOT_LAST; slot++) {
		if ((sc->sc_slots & __BIT(slot)) == 0) {
			if (nempty++ == 0)
				empty = slot;
			continue;
		}
		if (share && sc->sc_sharers[slot] != 0 &&
		    sc->sc_ipl[slot] == ipl && (best == 0 ||
		    sc->sc_sharers[slot] < sc->sc_sharers[best]))
			best = slot;
	}
	/* Without a slot to share, a device tree source also takes these. */
	if (empty != 0 && (best == 0 || nempty > CLIC_RESERVED))
		return empty;
	return best;
}

static void *
espintmtx_establish_slot(u_int src, int ipl, int (*func)(void *), void *arg,
    const char *xname, bool share)
{
	struct espintmtx_softc * const sc = espintmtx_sc;

	if (sc == NULL || src >= INTMTX_NSOURCES)
		return NULL;

	u_int slot = sc->sc_slot[src];
	if (slot == 0) {
		slot = espintmtx_find_slot(sc, ipl, share);
		if (slot == 0) {
			aprint_error_dev(sc->sc_dev, "no free CLIC slot\n");
			return NULL;
		}
		sc->sc_slot[src] = slot;
		if ((sc->sc_slots & __BIT(slot)) != 0) {
			/*
			 * The slot is in operation: count the source first, so
			 * that the handlers look at the matrix, and route it
			 * after its handler.
			 */
			sc->sc_sharers[slot]++;
			void * const ih = riscv_intc_establish_source(slot,
			    ipl, 0, func, arg, xname, espintmtx_mask);

			if (ih == NULL) {
				sc->sc_sharers[slot]--;
				sc->sc_slot[src] = 0;
				return NULL;
			}
			bus_space_write_4(sc->sc_bst, sc->sc_mtx_bsh,
			    INTMTX_SOURCE(src), slot);
			return ih;
		}
		sc->sc_slots |= __BIT(slot);
		if (share) {
			sc->sc_sharers[slot] = 1;
			sc->sc_ipl[slot] = ipl;
		}

		/* Leave the slot masked until the handler is in place. */
		bus_space_write_1(sc->sc_bst, sc->sc_clic_bsh,
		    CLIC_INTIE(slot), 0);
		bus_space_write_4(sc->sc_bst, sc->sc_mtx_bsh,
		    INTMTX_SOURCE(src), slot);
		const uint8_t attr = bus_space_read_1(sc->sc_bst,
		    sc->sc_clic_bsh, CLIC_INTATTR(slot));
		bus_space_write_1(sc->sc_bst, sc->sc_clic_bsh,
		    CLIC_INTATTR(slot), attr & ~CLIC_ATTR_TRIG);
		bus_space_write_1(sc->sc_bst, sc->sc_clic_bsh,
		    CLIC_INTCTL(slot), CLIC_CTL_MAX);
		bus_space_write_1(sc->sc_bst, sc->sc_clic_bsh,
		    CLIC_INTIP(slot), 0);
	}

	return riscv_intc_establish_source(slot, ipl, 0, func, arg,
	    xname, espintmtx_mask);
}

void *
espintmtx_establish_source(u_int src, int ipl, int (*func)(void *), void *arg,
    const char *xname)
{

	return espintmtx_establish_slot(src, ipl, func, arg, xname, false);
}

static int
espintmtx_handler(void *arg)
{
	struct espintmtx_softc * const sc = espintmtx_sc;
	const struct espintmtx_handler * const ih = arg;

	if (sc->sc_sharers[sc->sc_slot[ih->ih_src]] > 1 &&
	    (bus_space_read_4(sc->sc_bst, sc->sc_mtx_bsh,
	    INTMTX_STATUS(ih->ih_src)) & __BIT(ih->ih_src % 32)) == 0)
		return 0;
	return (*ih->ih_func)(ih->ih_arg);
}

void
espintmtx_source_enable(u_int src, bool on)
{
	struct espintmtx_softc * const sc = espintmtx_sc;

	if (sc == NULL || src >= INTMTX_NSOURCES || sc->sc_slot[src] == 0)
		return;

	const u_int slot = sc->sc_slot[src];
	const int s = splhigh();
	if (on)
		sc->sc_off &= ~__BIT(slot);
	else
		sc->sc_off |= __BIT(slot);
	espintmtx_mask(slot, !on);
	splx(s);
}

static void *
espintmtx_establish(device_t dev, u_int *specifier, int ipl, int flags,
    int (*func)(void *), void *arg, const char *xname)
{
	/* 1st cell is the source, 2nd the trigger; all sources are level. */
	const u_int src = be32toh(specifier[0]);
	if (src >= INTMTX_NSOURCES) {
		aprint_error_dev(dev, "source %u out of range\n", src);
		return NULL;
	}

	/* A handler without an argument gets the clock frame, not ours. */
	if (arg == NULL)
		return espintmtx_establish_slot(src, ipl, func, arg, xname,
		    false);

	/* This stays, as the handler does. */
	struct espintmtx_handler * const ih = kmem_alloc(sizeof(*ih), KM_SLEEP);
	*ih = (struct espintmtx_handler){
		.ih_src = src, .ih_func = func, .ih_arg = arg,
	};
	void * const cookie = espintmtx_establish_slot(src, ipl,
	    espintmtx_handler, ih, xname, true);
	if (cookie == NULL)
		kmem_free(ih, sizeof(*ih));
	return cookie;
}

static void
espintmtx_disestablish(device_t dev, void *ih)
{
	/* Handlers stay for the life of the system. */
}

static bool
espintmtx_intrstr(device_t dev, u_int *specifier, char *buf, size_t buflen)
{
	snprintf(buf, buflen, "%s source %u", device_xname(dev),
	    be32toh(specifier[0]));
	return true;
}

static struct fdtbus_interrupt_controller_func espintmtx_funcs = {
	.establish = espintmtx_establish,
	.disestablish = espintmtx_disestablish,
	.intrstr = espintmtx_intrstr,
};

static int
espintmtx_match(device_t parent, cfdata_t cf, void *aux)
{
	struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
espintmtx_attach(device_t parent, device_t self, void *aux)
{
	struct espintmtx_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	bus_addr_t addr;
	bus_size_t size;

	sc->sc_dev = self;
	sc->sc_bst = faa->faa_bst;

	if (fdtbus_get_reg(phandle, 0, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_mtx_bsh) != 0) {
		aprint_error(": couldn't map the matrix\n");
		return;
	}

	const int clic = of_find_bycompat(OF_finddevice("/"),
	    "esp,esp32s31-clic");
	if (clic <= 0 || fdtbus_get_reg(clic, 0, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_clic_bsh) != 0) {
		aprint_error(": couldn't map the CLIC\n");
		return;
	}

	/* Drop whatever routes the boot loaders left behind. */
	for (u_int slot = CLIC_SLOT_FIRST; slot <= CLIC_SLOT_LAST; slot++) {
		bus_space_write_1(sc->sc_bst, sc->sc_clic_bsh,
		    CLIC_INTIE(slot), 0);
	}
	for (u_int src = 0; src < INTMTX_NSOURCES; src++) {
		bus_space_write_4(sc->sc_bst, sc->sc_mtx_bsh,
		    INTMTX_SOURCE(src), 0);
	}

	espintmtx_sc = sc;

	const int error = fdtbus_register_interrupt_controller(self, phandle,
	    &espintmtx_funcs);
	if (error != 0) {
		aprint_error(": couldn't register with fdtbus: %d\n", error);
		return;
	}

	aprint_naive("\n");
	aprint_normal(": interrupt matrix, CLIC slots %u-%u\n",
	    CLIC_SLOT_FIRST, CLIC_SLOT_LAST);

	esp_rom_init();
}

CFATTACH_DECL_NEW(espintmtx, sizeof(struct espintmtx_softc),
    espintmtx_match, espintmtx_attach, NULL, NULL);
