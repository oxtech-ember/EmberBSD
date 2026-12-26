/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * ESP32-S31 ADC1: the voltages of analog inputs for envsys(4).
 *
 * The device tree gives each input as a channel node, and the pin group makes
 * the pins analog.  Software starts each conversion and waits for the result,
 * which takes some microseconds.  Register layout and order of the steps:
 * ESP-IDF v6.1, components/soc/esp32s31/register/soc/{adc,lp_peri_clkrst}_reg.h
 * (Apache-2.0 OR MIT), and esp_hal_ana_conv/esp32s31/include/hal/adc_ll.h and
 * esp_hal_regi2c/esp32s31 (Apache-2.0).  The radio uses ADC2, so this driver
 * does not touch it.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/systm.h>

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>
#include <dev/sysmon/sysmonvar.h>

#include <riscv/espressif/esp_adc_logic.h>

#define ADC_CTRL0		0x00
#define  ADC_STOP		__BIT(0)
#define  ADC_START		__BIT(1)
#define  ADC_TRIGGER		__BITS(3, 2)
#define  ADC_TRIGGER_SOFTWARE	__SHIFTIN(2, ADC_TRIGGER)
#define  ADC_PATTERN_LEN	__BITS(17, 14)	/* the number minus one */
#define  ADC_PATTERN_CLEAR	__BIT(22)
#define  ADC_PATTERN_TYPE	__BIT(23)
#define  ADC_CONTINUE		__BIT(25)
#define  ADC_POWER		__BITS(27, 26)
#define  ADC_POWER_ON		__SHIFTIN(3, ADC_POWER)
#define ADC_CTRL2		0x08
#define  ADC_TIMER_EN		__BIT(24)
#define ADC_PATTERN1		0x1c
#define  ADC_PATTERN_CHANNEL	__BITS(23, 20)
#define ADC_DATA		0x40
#define  ADC_DATA_MASK		__BITS(16, 0)
#define ADC_INT_RAW		0x68
#define ADC_INT_CLR		0x70
#define  ADC_INT_DONE		__BIT(31)
#define ADC_REF_CONTROL		0x78
#define  ADC_REF_DELAY		__BIT(29)
#define  ADC_REF_PRECHARGE	__BIT(30)
#define  ADC_REF_ON		__BIT(31)
#define ADC_CTRL_DATE		0x3fc
#define  ADC_CLK_EN		__BIT(31)

#define LP_CLKRST_ADC		0x20
#define  LP_ADC_DIV		__BITS(7, 0)
#define  LP_ADC_CLK_SEL		__BITS(29, 28)
#define  LP_ADC_CLK_XTAL	__SHIFTIN(1, LP_ADC_CLK_SEL)
#define  LP_ADC_CLK_EN		__BIT(30)
#define  LP_ADC_RST		__BIT(31)

#define PMU_HP_ACTIVE_BIAS	0x020
#define  PMU_BIAS_ON		__BIT(25)
#define PMU_ANA_PERI		0x208
#define  PMU_PERI_BUS_ON	__BIT(30)
#define  PMU_PERI_BUS_RUN	__BIT(31)	/* 0: reset */

/* The clocks of the radio, and the master of the bus to the analog blocks. */
#define ANA_CLK_CONF		0x018
#define  ANA_CLK_BUS		__BIT(2)
#define ANA_CMD(host)		(0x800 + 4 * (host))
#define  ANA_CMD_BLOCK		__BITS(7, 0)
#define  ANA_CMD_REG		__BITS(15, 8)
#define  ANA_CMD_DATA		__BITS(23, 16)
#define  ANA_CMD_WRITE		__BIT(24)
#define  ANA_CMD_BUSY		__BIT(25)
#define ANA_BLOCK_OFF		0x81c
#define  ANA_BLOCK_OFF_ALL	__BITS(23, 0)
#define  ANA_BLOCK_OFF_SAR1	__BIT(9)
#define ANA_BLOCK_HOST0		0x820
#define  ANA_BLOCK_HOST0_SAR1	__BIT(11)
#define ANA_SAR1		0x10
#define  SAR1_SELECT		1
#define   SAR1_REFERENCE	__BITS(5, 4)

#define EFUSE_BLOCK1(n)		(0x050 + 4 * (n))
#define EFUSE_BLOCK9(n)		(0x148 + 4 * (n))

#define ESPADC_CHANNELS		8
#define ESPADC_SAMPLES		16
#define ESPADC_TIMEOUT_US	100

struct espadc_softc {
	device_t		sc_dev;
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_bsh;
	bus_space_handle_t	sc_ana;
	struct sysmon_envsys	*sc_sme;
	struct espadc_line	sc_line[2];	/* odd, even channels */
	envsys_data_t		sc_sensor[ESPADC_CHANNELS];
};

#define ADC_READ(sc, r)		bus_space_read_4((sc)->sc_bst, (sc)->sc_bsh, r)
#define ADC_WRITE(sc, r, v)	bus_space_write_4((sc)->sc_bst, (sc)->sc_bsh, r, v)
#define ANA_READ(sc, r)		bus_space_read_4((sc)->sc_bst, (sc)->sc_ana, r)
#define ANA_WRITE(sc, r, v)	bus_space_write_4((sc)->sc_bst, (sc)->sc_ana, r, v)

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "espressif,esp32s31-adc" },
	DEVICE_COMPAT_EOL
};

/* Return the last answer of the bus, or -1 if it stays busy. */
static int
espadc_analog_wait(struct espadc_softc *sc, bus_size_t cmd)
{
	for (u_int us = 0; us < ESPADC_TIMEOUT_US; us++) {
		const uint32_t value = ANA_READ(sc, cmd);

		if ((value & ANA_CMD_BUSY) == 0)
			return __SHIFTOUT(value, ANA_CMD_DATA);
		delay(1);
	}
	return -1;
}

static int
espadc_analog(struct espadc_softc *sc, bus_size_t cmd, uint32_t value)
{
	if (espadc_analog_wait(sc, cmd) == -1)
		return -1;
	ANA_WRITE(sc, cmd, value);
	return espadc_analog_wait(sc, cmd);
}

/*
 * Select the reference that the calibration of the factory used.  The converter
 * keeps it while it has power.  The radio also uses this bus, but it starts
 * after the autoconfiguration.
 */
static bool
espadc_select(struct espadc_softc *sc)
{
	const uint32_t clock = ANA_READ(sc, ANA_CLK_CONF);
	const uint32_t reg = __SHIFTIN(ANA_SAR1, ANA_CMD_BLOCK) |
	    __SHIFTIN(SAR1_SELECT, ANA_CMD_REG);
	bus_size_t cmd;
	int value;

	ANA_WRITE(sc, ANA_CLK_CONF, clock | ANA_CLK_BUS);
	ANA_WRITE(sc, ANA_BLOCK_OFF, ANA_BLOCK_OFF_ALL & ~ANA_BLOCK_OFF_SAR1);
	cmd = ANA_CMD((ANA_READ(sc, ANA_BLOCK_HOST0) &
	    ANA_BLOCK_HOST0_SAR1) == 0);
	value = espadc_analog(sc, cmd, reg);
	if (value != -1) {
		value = (value & ~SAR1_REFERENCE) | __SHIFTIN(1, SAR1_REFERENCE);
		(void)espadc_analog(sc, cmd, reg | ANA_CMD_WRITE |
		    __SHIFTIN(value, ANA_CMD_DATA));
		if (espadc_analog(sc, cmd, reg) != value)
			value = -1;
	}
	ANA_WRITE(sc, ANA_CLK_CONF, clock);
	return value != -1;
}

static void
espadc_power(struct espadc_softc *sc, struct syscon *pmu)
{
	uint32_t peri, ref;

	/* The radio also needs the bias and the bus, and does not stop them. */
	syscon_lock(pmu);
	syscon_write_4(pmu, PMU_HP_ACTIVE_BIAS,
	    syscon_read_4(pmu, PMU_HP_ACTIVE_BIAS) | PMU_BIAS_ON);
	peri = syscon_read_4(pmu, PMU_ANA_PERI) & ~PMU_PERI_BUS_RUN;
	syscon_write_4(pmu, PMU_ANA_PERI, peri);
	delay(1);
	syscon_write_4(pmu, PMU_ANA_PERI, peri | PMU_PERI_BUS_ON);
	syscon_write_4(pmu, PMU_ANA_PERI, peri | PMU_PERI_BUS_ON |
	    PMU_PERI_BUS_RUN);
	syscon_unlock(pmu);

	ref = ADC_READ(sc, ADC_REF_CONTROL) &
	    ~(ADC_REF_ON | ADC_REF_PRECHARGE | ADC_REF_DELAY);
	ADC_WRITE(sc, ADC_REF_CONTROL, ref | ADC_REF_PRECHARGE);
	delay(2);
	ADC_WRITE(sc, ADC_REF_CONTROL, ref | ADC_REF_ON);
	delay(600);
	ADC_WRITE(sc, ADC_REF_CONTROL, ref | ADC_REF_ON | ADC_REF_DELAY);
	delay(2);
	ADC_WRITE(sc, ADC_CTRL0, ADC_READ(sc, ADC_CTRL0) | ADC_POWER_ON);
	delay(10);
}

static bool
espadc_convert(struct espadc_softc *sc, uint32_t ctrl, uint32_t *sum)
{
	ADC_WRITE(sc, ADC_INT_CLR, ADC_INT_DONE);
	ADC_WRITE(sc, ADC_CTRL0, ctrl | ADC_START);
	for (u_int us = 0; us < ESPADC_TIMEOUT_US; us++) {
		if ((ADC_READ(sc, ADC_INT_RAW) & ADC_INT_DONE) != 0) {
			*sum += ADC_READ(sc, ADC_DATA) & ADC_DATA_MASK;
			return true;
		}
		delay(1);
	}
	return false;
}

/* sysmon_envsys(9) lets one caller in at a time. */
static void
espadc_refresh(struct sysmon_envsys *sme, envsys_data_t *edata)
{
	struct espadc_softc * const sc = sme->sme_cookie;
	const u_int channel = edata->private;
	const bool negative = (channel & 1) == 0;
	uint32_t ctrl, sum = 0;

	ctrl = ADC_READ(sc, ADC_CTRL0);
	ctrl &= ~(ADC_STOP | ADC_START | ADC_TRIGGER | ADC_PATTERN_LEN |
	    ADC_PATTERN_CLEAR | ADC_CONTINUE | ADC_POWER);
	ctrl |= ADC_TRIGGER_SOFTWARE | ADC_PATTERN_TYPE | ADC_POWER_ON;
	ADC_WRITE(sc, ADC_CTRL0, ctrl | ADC_STOP);
	ADC_WRITE(sc, ADC_PATTERN1, __SHIFTIN(channel, ADC_PATTERN_CHANNEL));
	ADC_WRITE(sc, ADC_CTRL0, ctrl | ADC_PATTERN_CLEAR);
	ADC_WRITE(sc, ADC_CTRL0, ctrl);

	edata->state = ENVSYS_SINVALID;
	for (u_int i = 0; i < ESPADC_SAMPLES; i++)
		if (!espadc_convert(sc, ctrl, &sum))
			return;
	edata->value_cur = espadc_microvolts(sum, ESPADC_SAMPLES, negative,
	    sc->sc_line[negative]);
	edata->state = ENVSYS_SVALID;
}

static int
espadc_match(device_t parent, cfdata_t cf, void *aux)
{
	const struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
espadc_attach(device_t parent, device_t self, void *aux)
{
	struct espadc_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	struct syscon *clkrst, *efuse, *pmu;
	uint32_t cal[2], clock, mac3;
	bus_addr_t addr;
	bus_size_t size;
	int error;

	sc->sc_dev = self;
	sc->sc_bst = faa->faa_bst;
	clkrst = fdtbus_syscon_acquire(phandle, "espressif,syscon");
	efuse = fdtbus_syscon_acquire(phandle, "espressif,efuse");
	pmu = fdtbus_syscon_acquire(phandle, "espressif,pmu");
	if (clkrst == NULL || efuse == NULL || pmu == NULL ||
	    fdtbus_get_reg(phandle, 0, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_bsh) != 0 ||
	    fdtbus_get_reg(phandle, 1, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_ana) != 0) {
		aprint_error(": missing registers or a syscon\n");
		return;
	}

	syscon_lock(clkrst);
	clock = syscon_read_4(clkrst, LP_CLKRST_ADC);
	clock &= ~(LP_ADC_DIV | LP_ADC_CLK_SEL | LP_ADC_RST);
	clock |= LP_ADC_CLK_EN | LP_ADC_CLK_XTAL | __SHIFTIN(4, LP_ADC_DIV);
	syscon_write_4(clkrst, LP_CLKRST_ADC, clock | LP_ADC_RST);
	syscon_write_4(clkrst, LP_CLKRST_ADC, clock);
	syscon_unlock(clkrst);
	ADC_WRITE(sc, ADC_CTRL_DATE, ADC_READ(sc, ADC_CTRL_DATE) | ADC_CLK_EN);
	ADC_WRITE(sc, ADC_CTRL2, ADC_READ(sc, ADC_CTRL2) & ~ADC_TIMER_EN);
	espadc_power(sc, pmu);
	if (!espadc_select(sc)) {
		aprint_error(": cannot select the reference\n");
		ADC_WRITE(sc, ADC_CTRL0,
		    ADC_READ(sc, ADC_CTRL0) & ~ADC_POWER);
		ADC_WRITE(sc, ADC_REF_CONTROL, 0);
		return;
	}

	syscon_lock(efuse);
	mac3 = syscon_read_4(efuse, EFUSE_BLOCK1(3));
	cal[0] = syscon_read_4(efuse, EFUSE_BLOCK9(0));
	cal[1] = syscon_read_4(efuse, EFUSE_BLOCK9(1));
	syscon_unlock(efuse);
	for (u_int i = 0; i < __arraycount(sc->sc_line); i++)
		sc->sc_line[i] = espadc_line(mac3, cal, i != 0);

	aprint_naive("\n");
	aprint_normal(": 12-bit ADC\n");

	sc->sc_sme = sysmon_envsys_create();
	sc->sc_sme->sme_name = device_xname(self);
	sc->sc_sme->sme_cookie = sc;
	sc->sc_sme->sme_refresh = espadc_refresh;
	for (int child = OF_child(phandle); child != 0; child = OF_peer(child)) {
		const char *label = fdtbus_get_string(child, "label");
		envsys_data_t *edata;

		if (fdtbus_get_reg(child, 0, &addr, NULL) != 0 ||
		    addr >= ESPADC_CHANNELS || label == NULL ||
		    sc->sc_sensor[addr].units != 0) {
			aprint_error_dev(self, "invalid channel node\n");
			continue;
		}
		edata = &sc->sc_sensor[addr];
		edata->units = ENVSYS_SVOLTS_DC;
		edata->state = ENVSYS_SINVALID;
		edata->private = (int)addr;
		strlcpy(edata->desc, label, sizeof(edata->desc));
		error = sysmon_envsys_sensor_attach(sc->sc_sme, edata);
		if (error != 0)
			aprint_error_dev(self, "cannot add %s: %d\n", label, error);
	}
	error = sysmon_envsys_register(sc->sc_sme);
	if (error != 0) {
		aprint_error_dev(self, "cannot register with sysmon: %d\n", error);
		sysmon_envsys_destroy(sc->sc_sme);
	}
}

CFATTACH_DECL_NEW(espadc, sizeof(struct espadc_softc), espadc_match,
    espadc_attach, NULL, NULL);
