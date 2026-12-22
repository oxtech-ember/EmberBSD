/*-
 * Copyright (c) 2026 Anton and EmberBSD contributors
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
 * Origin: EmberBSD (AI-assisted); Allwinner A100/A133 thermal sensors.
 *
 * Three sensors (CPU, GPU, DDR) with the H6 register layout.  The driver
 * calibrates them from the EFUSE, polls them once a second and asks for
 * CPU throttling while the chip is hot.  The limits follow the passive
 * trip points of the YS-M33 vendor device tree.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/callout.h>
#include <sys/device.h>
#include <sys/systm.h>

#include <dev/sysmon/sysmonvar.h>

#include <dev/fdt/fdtvar.h>

#include <arm/sunxi/sunxi_sid.h>
#include <arm/sunxi/sun50i_a133_ths.h>

#define	THS_CTRL		0x00
#define	 THS_CTRL_T_SAMPLE	__BITS(31,16)
#define	 THS_CTRL_T_ACQ		__BITS(15,0)
#define	THS_EN			0x04
#define	THS_PER			0x08
#define	 THS_PER_THERMAL	__BITS(31,12)
#define	THS_MFC			0x30
#define	 THS_MFC_FILTER_EN	__BIT(2)
#define	 THS_MFC_FILTER_TYPE	__BITS(1,0)
#define	THS_CDATA(n)		(0xa0 + 4 * ((n) / 2))
#define	 THS_CDATA_SHIFT(n)	(16 * ((n) % 2))
#define	THS_DATA(n)		(0xc0 + 4 * (n))

#define	THS_T_SAMPLE		479	/* 20 us at 24 MHz */
#define	THS_T_ACQ		47	/* 2 us */
#define	THS_PERIOD		365	/* about 0.25 s */
#define	THS_FILTER_TYPE		1

#define	THS_WARN_MC		80000
#define	THS_CRIT_MC		105000
#define	THS_THROTTLE_ON_MC	80000
#define	THS_THROTTLE_OFF_MC	70000
#define	THS_BLIND_LIMIT		5	/* seconds without a reading */

#define	THS_MC_TO_UK(mc)	((mc) * 1000 + 273150000)

struct sun50i_a133_ths_softc {
	device_t		sc_dev;
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_bsh;

	struct sysmon_envsys	*sc_sme;
	envsys_data_t		sc_data[A133_THS_NSENSORS];

	callout_t		sc_tick;
	u_int			sc_blind;
	bool			sc_throttled;
	bool			sc_calibrated;
};

#define	RD4(sc, reg)		\
	bus_space_read_4((sc)->sc_bst, (sc)->sc_bsh, (reg))
#define	WR4(sc, reg, val)	\
	bus_space_write_4((sc)->sc_bst, (sc)->sc_bsh, (reg), (val))

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "allwinner,sun50i-a133-ths" },
	DEVICE_COMPAT_EOL
};

static const char * const sun50i_a133_ths_names[A133_THS_NSENSORS] = {
	"CPU", "GPU", "DDR"
};

static struct sun50i_a133_ths_softc *a133_ths_ready_softc;

bool
sun50i_a133_ths_ready(void)
{

	return a133_ths_ready_softc != NULL;
}

static bool
sun50i_a133_ths_calibrate(struct sun50i_a133_ths_softc *sc)
{
	uint32_t efuse[2], cdata, val;
	u_int n;
	bool all = true;

	if (sunxi_sid_read(A133_THS_EFUSE_OFFSET, efuse, 2) != 0)
		return false;

	for (n = 0; n < A133_THS_NSENSORS; n++) {
		if (!sun50i_a133_ths_cdata(efuse, n, &cdata)) {
			all = false;
			continue;
		}
		val = RD4(sc, THS_CDATA(n));
		val &= ~(A133_THS_CODE_MASK << THS_CDATA_SHIFT(n));
		val |= cdata << THS_CDATA_SHIFT(n);
		WR4(sc, THS_CDATA(n), val);
	}
	return all;
}

/* Temperature of sensor n, or EIO while it has no valid code. */
static int
sun50i_a133_ths_read(struct sun50i_a133_ths_softc *sc, u_int n, int *mc)
{
	const uint32_t code = RD4(sc, THS_DATA(n)) & A133_THS_CODE_MASK;

	if (code == 0 || code == A133_THS_CODE_MASK)
		return EIO;
	*mc = sun50i_a133_ths_temp(code);
	return 0;
}

static int
sun50i_a133_ths_get_temp(device_t dev, const void *data, size_t len, int *mc)
{
	struct sun50i_a133_ths_softc * const sc = device_private(dev);
	const uint32_t *spec = data;
	uint32_t index;

	if (len != sizeof(*spec) || data == NULL || mc == NULL)
		return EINVAL;
	index = be32toh(spec[0]);
	if (index >= A133_THS_NSENSORS)
		return EINVAL;
	return sun50i_a133_ths_read(sc, index, mc);
}

static const struct fdtbus_thermal_controller_func sun50i_a133_ths_funcs = {
	.get_temp = sun50i_a133_ths_get_temp,
};

static void
sun50i_a133_ths_refresh(struct sysmon_envsys *sme, envsys_data_t *edata)
{
	struct sun50i_a133_ths_softc * const sc = sme->sme_cookie;
	int mc;

	if (sun50i_a133_ths_read(sc, edata->private, &mc) != 0) {
		edata->state = ENVSYS_SINVALID;
		return;
	}
	edata->value_cur = THS_MC_TO_UK(mc);
	edata->state = ENVSYS_SVALID;
}

/*
 * Once a second.  The throttle request repeats while the chip is hot, so a
 * CPU frequency driver that attaches later still gets it.  A sensor that
 * stops answering counts as hot.
 */
static void
sun50i_a133_ths_tick(void *arg)
{
	struct sun50i_a133_ths_softc * const sc = arg;
	int hottest = INT_MIN, mc;
	u_int n, valid = 0;

	for (n = 0; n < A133_THS_NSENSORS; n++) {
		if (sun50i_a133_ths_read(sc, n, &mc) == 0) {
			hottest = MAX(hottest, mc);
			valid++;
		}
	}
	if (valid == A133_THS_NSENSORS)
		sc->sc_blind = 0;
	else if (sc->sc_blind < THS_BLIND_LIMIT)
		sc->sc_blind++;

	if (hottest >= THS_THROTTLE_ON_MC || sc->sc_blind >= THS_BLIND_LIMIT) {
		sc->sc_throttled = true;
		pmf_event_inject(NULL, PMFE_THROTTLE_ENABLE);
	} else if (sc->sc_throttled && sc->sc_blind == 0 &&
	    hottest <= THS_THROTTLE_OFF_MC) {
		sc->sc_throttled = false;
		pmf_event_inject(NULL, PMFE_THROTTLE_DISABLE);
	}
	callout_schedule(&sc->sc_tick, hz);
}

static void
sun50i_a133_ths_get_limits(struct sysmon_envsys *sme, envsys_data_t *edata,
    sysmon_envsys_lim_t *lim, uint32_t *props)
{

	lim->sel_warnmax = THS_MC_TO_UK(THS_WARN_MC);
	lim->sel_critmax = THS_MC_TO_UK(THS_CRIT_MC);
	*props = PROP_WARNMAX | PROP_CRITMAX;
}

static int
sun50i_a133_ths_match(device_t parent, cfdata_t cf, void *aux)
{
	struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
sun50i_a133_ths_attach(device_t parent, device_t self, void *aux)
{
	struct sun50i_a133_ths_softc * const sc = device_private(self);
	struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	struct fdtbus_reset *rst;
	struct clk *clk;
	bus_addr_t addr;
	bus_size_t size;
	u_int n;

	if (fdtbus_get_reg(phandle, 0, &addr, &size) != 0) {
		aprint_error(": couldn't get registers\n");
		return;
	}

	sc->sc_dev = self;
	sc->sc_bst = faa->faa_bst;
	if (bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_bsh) != 0) {
		aprint_error(": couldn't map registers\n");
		return;
	}

	clk = fdtbus_clock_get_index(phandle, 0);
	if (clk == NULL || clk_enable(clk) != 0) {
		aprint_error(": couldn't enable the bus clock\n");
		return;
	}
	rst = fdtbus_reset_get_index(phandle, 0);
	if (rst == NULL || fdtbus_reset_deassert(rst) != 0) {
		aprint_error(": couldn't de-assert reset\n");
		return;
	}

	aprint_naive("\n");
	aprint_normal(": Thermal sensors\n");

	sc->sc_calibrated = sun50i_a133_ths_calibrate(sc);
	if (!sc->sc_calibrated)
		aprint_error_dev(self, "no factory calibration\n");

	WR4(sc, THS_CTRL, __SHIFTIN(THS_T_SAMPLE, THS_CTRL_T_SAMPLE) |
	    __SHIFTIN(THS_T_ACQ, THS_CTRL_T_ACQ));
	WR4(sc, THS_MFC, THS_MFC_FILTER_EN |
	    __SHIFTIN(THS_FILTER_TYPE, THS_MFC_FILTER_TYPE));
	WR4(sc, THS_PER, __SHIFTIN(THS_PERIOD, THS_PER_THERMAL));
	WR4(sc, THS_EN, __BITS(A133_THS_NSENSORS - 1, 0));

	sc->sc_sme = sysmon_envsys_create();
	sc->sc_sme->sme_name = device_xname(self);
	sc->sc_sme->sme_cookie = sc;
	sc->sc_sme->sme_refresh = sun50i_a133_ths_refresh;
	sc->sc_sme->sme_get_limits = sun50i_a133_ths_get_limits;
	for (n = 0; n < A133_THS_NSENSORS; n++) {
		sc->sc_data[n].private = n;
		sc->sc_data[n].units = ENVSYS_STEMP;
		sc->sc_data[n].state = ENVSYS_SINVALID;
		sc->sc_data[n].flags = ENVSYS_FMONLIMITS;
		strlcpy(sc->sc_data[n].desc, sun50i_a133_ths_names[n],
		    sizeof(sc->sc_data[n].desc));
		if (sysmon_envsys_sensor_attach(sc->sc_sme,
		    &sc->sc_data[n]) != 0)
			goto fail;
	}
	if (sysmon_envsys_register(sc->sc_sme) != 0)
		goto fail;

	if (fdtbus_register_thermal_controller(self, phandle,
	    &sun50i_a133_ths_funcs) != 0)
		aprint_error_dev(self, "couldn't register thermal provider\n");

	callout_init(&sc->sc_tick, CALLOUT_MPSAFE);
	callout_setfunc(&sc->sc_tick, sun50i_a133_ths_tick, sc);
	callout_schedule(&sc->sc_tick, hz);

	if (sc->sc_calibrated)
		a133_ths_ready_softc = sc;
	return;

fail:
	aprint_error_dev(self, "couldn't register sensors\n");
	sysmon_envsys_destroy(sc->sc_sme);
}

CFATTACH_DECL_NEW(sun50i_a133_ths, sizeof(struct sun50i_a133_ths_softc),
    sun50i_a133_ths_match, sun50i_a133_ths_attach, NULL, NULL);
