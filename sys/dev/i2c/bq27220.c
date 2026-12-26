/*
 * Copyright (c) 2026 EmberBSD contributors
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/conf.h>
#include <sys/bus.h>
#include <sys/kernel.h>
#include <sys/proc.h>

#include <dev/i2c/i2cvar.h>
#include <dev/fdt/fdtvar.h>
#include <dev/sysmon/sysmonvar.h>

#include "bq27220_logic.h"

#define BQ27220_REG_TEMPERATURE	0x06
#define BQ27220_REG_VOLTAGE	0x08
#define BQ27220_REG_CURRENT	0x0c
#define BQ27220_REG_FULL	0x12	/* mAh, learned */
#define BQ27220_REG_SOC		0x2c
#define BQ27220_REG_STATUS	0x3a
#define  BQ27220_STATUS_ACCESS	__BITS(2, 1)
#define   BQ27220_ACCESS_FULL	__SHIFTIN(1, BQ27220_STATUS_ACCESS)
#define   BQ27220_ACCESS_SEALED	__SHIFTIN(3, BQ27220_STATUS_ACCESS)
#define  BQ27220_STATUS_READY	__BIT(5)
#define  BQ27220_STATUS_CONFIG	__BIT(10)
#define BQ27220_REG_CAPACITY	0x3c
#define BQ27220_REG_BLOCK	0x3e
#define BQ27220_REG_CHECKSUM	0x60

#define BQ27220_REG_CONTROL	0x00
#define BQ27220_CMD_SEAL	0x0030
#define BQ27220_CMD_CONFIG	0x0090
#define BQ27220_CMD_CONFIG_DONE	0x0091	/* and start again */
#define BQ27220_CMD_CONFIG_EXIT	0x0092
#define BQ27220_CMD_UNSEAL1	0x0414
#define BQ27220_CMD_UNSEAL2	0x3672
#define BQ27220_CMD_FULL_ACCESS	0xffff

#define BQ27220_MEM_TAPER	0x9201	/* mA at the end of a charge */
#define BQ27220_MEM_NEAR_FULL	0x926b	/* mAh below full */
#define BQ27220_MEM_GAUGING	0x929b
#define  BQ27220_GAUGING_DEFAULT 0x102a
#define  BQ27220_GAUGING_LIMIT	__BIT(8)	/* learn up to the design */
#define BQ27220_MEM_CAPACITY	0x929d	/* learned and design, mAh */

struct bq27220_softc {
	device_t sc_dev;
	i2c_tag_t sc_i2c;
	i2c_addr_t sc_addr;
	struct sysmon_envsys *sc_sme;
	envsys_data_t sc_sensor[BQ27220_NSENSORS];
};

struct bq27220_sensor_desc {
	uint8_t reg;
	uint32_t units;
	uint32_t flags;
	const char *desc;
};

static const struct bq27220_sensor_desc bq27220_sensors[] = {
	[BQ27220_SENSOR_VOLTAGE] = {
		BQ27220_REG_VOLTAGE, ENVSYS_SVOLTS_DC, 0, "battery voltage"
	},
	[BQ27220_SENSOR_CURRENT] = {
		BQ27220_REG_CURRENT, ENVSYS_SAMPS, 0, "battery current"
	},
	[BQ27220_SENSOR_TEMPERATURE] = {
		BQ27220_REG_TEMPERATURE, ENVSYS_STEMP, 0, "gauge temperature"
	},
	[BQ27220_SENSOR_SOC] = {
		BQ27220_REG_SOC, ENVSYS_INTEGER,
		ENVSYS_FPERCENT | ENVSYS_FVALID_MAX, "battery charge"
	},
};

static const struct device_compatible_entry bq27220_compat[] = {
	{ .compat = "ti,bq27220" },
	DEVICE_COMPAT_EOL
};

static int	bq27220_match(device_t, cfdata_t, void *);
static void	bq27220_attach(device_t, device_t, void *);
static void	bq27220_setup(device_t);
static void	bq27220_refresh(struct sysmon_envsys *, envsys_data_t *);
static int	bq27220_read_word(struct bq27220_softc *, uint8_t, uint16_t *);

CFATTACH_DECL_NEW(bq27220g, sizeof(struct bq27220_softc),
	bq27220_match, bq27220_attach, NULL, NULL);

static int
bq27220_match(device_t parent, cfdata_t match, void *aux)
{
	struct i2c_attach_args *ia = aux;

	return iic_compatible_match(ia, bq27220_compat);
}

static void
bq27220_attach(device_t parent, device_t self, void *aux)
{
	struct bq27220_softc *sc = device_private(self);
	struct i2c_attach_args *ia = aux;

	sc->sc_dev = self;
	sc->sc_i2c = ia->ia_tag;
	sc->sc_addr = ia->ia_addr;

	aprint_naive("\n");
	aprint_normal(": TI BQ27220 fuel gauge\n");

	/* The bus and the waits need interrupts and a thread. */
	config_interrupts(self, bq27220_setup);
}

static int
bq27220_write(struct bq27220_softc *sc, uint8_t reg, const uint8_t *data,
    size_t len)
{
	int error;

	error = iic_acquire_bus(sc->sc_i2c, 0);
	if (error != 0)
		return error;
	error = iic_exec(sc->sc_i2c, I2C_OP_WRITE_WITH_STOP, sc->sc_addr,
	    &reg, sizeof(reg), __UNCONST(data), len, 0);
	iic_release_bus(sc->sc_i2c, 0);
	(void)kpause("bq27220", false, mstohz(10), NULL);
	return error;
}

static int
bq27220_read(struct bq27220_softc *sc, uint8_t reg, uint16_t *value)
{
	int error;

	error = iic_acquire_bus(sc->sc_i2c, 0);
	if (error != 0)
		return error;
	error = bq27220_read_word(sc, reg, value);
	iic_release_bus(sc->sc_i2c, 0);
	return error;
}

static int
bq27220_command(struct bq27220_softc *sc, uint16_t command)
{
	const uint8_t data[2] = { command & 0xff, command >> 8 };

	return bq27220_write(sc, BQ27220_REG_CONTROL, data, sizeof(data));
}

static int
bq27220_write_memory(struct bq27220_softc *sc, uint16_t address,
    const uint16_t *values, size_t count)
{
	uint8_t block[6], commit[2];
	const size_t len = 2 + 2 * count;
	int error;

	KASSERT(len <= sizeof(block));
	commit[0] = bq27220_encode_block(address, values, count, block);
	commit[1] = len + 2;
	error = bq27220_write(sc, BQ27220_REG_BLOCK, block, len);
	return error != 0 ? error :
	    bq27220_write(sc, BQ27220_REG_CHECKSUM, commit, sizeof(commit));
}

/* The chip needs up to some seconds for a new state. */
static int
bq27220_wait(struct bq27220_softc *sc, uint16_t mask, uint16_t value)
{
	uint16_t status;

	for (int i = 0; i < 10; i++) {
		if (bq27220_read(sc, BQ27220_REG_STATUS, &status) == 0 &&
		    (status & mask) == value)
			return 0;
		(void)kpause("bq27220", false, mstohz(500), NULL);
	}
	return ETIMEDOUT;
}

/*
 * The chip starts with a battery of 3000 mAh and keeps another value only while
 * it has power.  The steps and the addresses: the BQ27220 driver of Espressif,
 * esp-iot-solution commit 060685dcf82e8def96cd3e8eae62a3368fac13cd
 * (Apache-2.0).
 */
static int
bq27220_configure(struct bq27220_softc *sc, uint16_t capacity, uint16_t taper)
{
	const uint16_t both[2] = { capacity, capacity };
	/* Else a battery of 65 mAh gets 100 mAh after one discharge. */
	const uint16_t gauging = BQ27220_GAUGING_DEFAULT |
	    BQ27220_GAUGING_LIMIT;
	/* The same part of the capacity as in the defaults of the chip. */
	const uint16_t near_full = capacity / 15;
	uint16_t status;
	int error;

	/* The chip refuses the keys for some seconds after a new start. */
	for (int i = 0; ; i++) {
		error = bq27220_read(sc, BQ27220_REG_STATUS, &status);
		if (error != 0)
			return error;
		if ((status & BQ27220_STATUS_ACCESS) != BQ27220_ACCESS_SEALED)
			break;
		if (i == 10)
			return EACCES;
		if (i != 0)
			(void)kpause("bq27220", false, mstohz(500), NULL);
		(void)bq27220_command(sc, BQ27220_CMD_UNSEAL1);
		(void)bq27220_command(sc, BQ27220_CMD_UNSEAL2);
	}
	(void)bq27220_command(sc, BQ27220_CMD_FULL_ACCESS);
	(void)bq27220_command(sc, BQ27220_CMD_FULL_ACCESS);
	error = bq27220_wait(sc, BQ27220_STATUS_ACCESS, BQ27220_ACCESS_FULL);
	if (error != 0)
		goto seal;

	error = bq27220_command(sc, BQ27220_CMD_CONFIG);
	if (error == 0)
		error = bq27220_wait(sc, BQ27220_STATUS_CONFIG,
		    BQ27220_STATUS_CONFIG);
	if (error == 0 && taper != 0)
		error = bq27220_write_memory(sc, BQ27220_MEM_TAPER, &taper, 1);
	if (error == 0)
		error = bq27220_write_memory(sc, BQ27220_MEM_NEAR_FULL,
		    &near_full, 1);
	if (error == 0)
		error = bq27220_write_memory(sc, BQ27220_MEM_GAUGING,
		    &gauging, 1);
	if (error == 0)
		error = bq27220_write_memory(sc, BQ27220_MEM_CAPACITY, both, 2);
	if (error == 0)
		error = bq27220_command(sc, BQ27220_CMD_CONFIG_DONE);
	if (error == 0)
		error = bq27220_wait(sc, BQ27220_STATUS_CONFIG |
		    BQ27220_STATUS_READY, BQ27220_STATUS_READY);
	if (error != 0) {
		/* The chip does not measure in this mode. */
		(void)bq27220_command(sc, BQ27220_CMD_CONFIG_EXIT);
		(void)bq27220_wait(sc, BQ27220_STATUS_CONFIG, 0);
	}
 seal:
	(void)bq27220_command(sc, BQ27220_CMD_SEAL);
	return error;
}

/* Give the chip the battery of the device tree, once for each power-up. */
static void
bq27220_battery(struct bq27220_softc *sc)
{
	const int phandle = devhandle_to_of(device_handle(sc->sc_dev));
	const int battery = fdtbus_get_phandle(phandle,
	    "monitored-battery");
	uint32_t uah, ua = 0;
	uint16_t capacity, full, status;
	int error;

	if (battery == -1 ||
	    of_getprop_uint32(battery, "charge-full-design-microamp-hours",
	    &uah) != 0 || uah < 1000 || uah / 1000 > INT16_MAX)
		return;
	(void)of_getprop_uint32(battery, "charge-term-current-microamp", &ua);

	if (bq27220_read(sc, BQ27220_REG_CAPACITY, &capacity) != 0 ||
	    bq27220_read(sc, BQ27220_REG_FULL, &full) != 0 ||
	    bq27220_read(sc, BQ27220_REG_STATUS, &status) != 0 ||
	    (capacity == uah / 1000 && full <= capacity &&
	    (status & BQ27220_STATUS_CONFIG) == 0))
		return;
	error = bq27220_configure(sc, uah / 1000, bq27220_taper(ua / 1000));
	if (error == 0)
		aprint_normal_dev(sc->sc_dev,
		    "battery of %u mAh, was %u (learned %u)\n",
		    uah / 1000, capacity, full);
	else
		aprint_error_dev(sc->sc_dev,
		    "couldn't set the battery capacity: %d\n", error);
}

static void
bq27220_setup(device_t self)
{
	struct bq27220_softc * const sc = device_private(self);
	size_t i;
	int error;

	bq27220_battery(sc);

	sc->sc_sme = sysmon_envsys_create();
	if (sc->sc_sme == NULL) {
		aprint_error_dev(self, "couldn't create envsys device\n");
		return;
	}
	sc->sc_sme->sme_name = device_xname(self);
	sc->sc_sme->sme_cookie = sc;
	sc->sc_sme->sme_refresh = bq27220_refresh;
	sc->sc_sme->sme_flags = SME_INIT_REFRESH;

	for (i = 0; i < __arraycount(bq27220_sensors); i++) {
		envsys_data_t *sensor = &sc->sc_sensor[i];

		sensor->private = i;
		sensor->units = bq27220_sensors[i].units;
		sensor->flags = bq27220_sensors[i].flags;
		if (i == BQ27220_SENSOR_SOC)
			sensor->value_max = 100;
		sensor->state = ENVSYS_SINVALID;
		strlcpy(sensor->desc, bq27220_sensors[i].desc,
		    sizeof(sensor->desc));
		error = sysmon_envsys_sensor_attach(sc->sc_sme, sensor);
		if (error != 0) {
			aprint_error_dev(self,
			    "couldn't attach envsys sensor: %d\n", error);
			sysmon_envsys_destroy(sc->sc_sme);
			sc->sc_sme = NULL;
			return;
		}
	}

	error = sysmon_envsys_register(sc->sc_sme);
	if (error != 0) {
		aprint_error_dev(self, "couldn't register envsys device: %d\n",
		    error);
		sysmon_envsys_destroy(sc->sc_sme);
		sc->sc_sme = NULL;
	}
}

static void
bq27220_refresh(struct sysmon_envsys *sme, envsys_data_t *edata)
{
	struct bq27220_softc *sc = sme->sme_cookie;
	enum bq27220_sensor sensor = edata->private;
	uint16_t raw;
	int32_t value;
	int error;

	edata->state = ENVSYS_SINVALID;
	if ((unsigned)sensor >= BQ27220_NSENSORS)
		return;

	error = iic_acquire_bus(sc->sc_i2c, 0);
	if (error != 0)
		return;
	error = bq27220_read_word(sc, bq27220_sensors[sensor].reg, &raw);
	iic_release_bus(sc->sc_i2c, 0);
	if (error != 0 || !bq27220_sensor_value(sensor, raw, &value))
		return;

	edata->value_cur = value;
	edata->state = ENVSYS_SVALID;
}

static int
bq27220_read_word(struct bq27220_softc *sc, uint8_t command, uint16_t *value)
{
	uint8_t bytes[2];
	int error;

	error = iic_exec(sc->sc_i2c, I2C_OP_READ_WITH_STOP, sc->sc_addr,
	    &command, sizeof(command), bytes, sizeof(bytes), 0);
	if (error != 0)
		return error;

	*value = bq27220_decode_word(bytes);
	return 0;
}
