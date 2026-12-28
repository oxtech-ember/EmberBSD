/*
 * Copyright (c) 2026 The EmberBSD Project
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met: 1. Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer. 2.
 * Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER "AS IS" AND ANY EXPRESS
 * OR IMPLIED WARRANTIES ARE DISCLAIMED.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/conf.h>
#include <sys/bus.h>
#include <sys/kernel.h>
#include <sys/mutex.h>
#include <sys/proc.h>

#include <dev/i2c/i2cvar.h>
#include <dev/sysmon/sysmonvar.h>

#if !defined(__has_include) || !__has_include(<bmi270.h>)
#error "Missing prepared BMI270 headers; install devel/bmi270-sensorapi in EXTERNAL_TOOLCHAIN"
#endif
#include <bmi270.h>

#include "bmi270_math.h"

/* The chip takes an 8 KiB firmware; short writes add address overhead. */
#define BMI270_I2C_READ_WRITE_LEN	128
#define BMI270_NSENSORS			6
#define BMI270_RETRY_SECONDS		60

enum bmi270_axis {
	BMI270_ACCEL_X,
	BMI270_ACCEL_Y,
	BMI270_ACCEL_Z,
	BMI270_GYRO_X,
	BMI270_GYRO_Y,
	BMI270_GYRO_Z
};

struct bmi270_softc {
	device_t sc_self;
	i2c_tag_t sc_i2c;
	i2c_addr_t sc_addr;
	struct bmi2_dev sc_dev;
	struct sysmon_envsys *sc_sme;
	envsys_data_t sc_sensor[BMI270_NSENSORS];
	kmutex_t sc_lock;		/* all below, and sc_dev */
	bool sc_ready;			/* firmware loaded */
	bool sc_on;			/* the sensors measure */
	bool sc_failed;
	unsigned int sc_failed_at;	/* ticks */
};

static const char * const bmi270_sensor_desc[BMI270_NSENSORS] = {
	"accel X (um/s^2)", "accel Y (um/s^2)", "accel Z (um/s^2)",
	"gyro X (mdps)", "gyro Y (mdps)", "gyro Z (mdps)"
};

static const struct device_compatible_entry bmi270_compat[] = {
	{ .compat = "bosch,bmi270" },
	DEVICE_COMPAT_EOL
};

static int	bmi270_match(device_t, cfdata_t, void *);
static void	bmi270_attach(device_t, device_t, void *);
static bool	bmi270_suspend(device_t, const pmf_qual_t *);
static int8_t	bmi270_configure(struct bmi270_softc *);
static int8_t	bmi270_switch(struct bmi270_softc *, bool);
static void	bmi270_refresh(struct sysmon_envsys *, envsys_data_t *);
static void	bmi270_read(struct bmi270_softc *, envsys_data_t *);
static int	bmi270_exec(struct bmi270_softc *, i2c_op_t, uint8_t, void *,
		    size_t);
static int8_t	bmi270_i2c_read(uint8_t, uint8_t *, uint32_t, void *);
static int8_t	bmi270_i2c_write(uint8_t, const uint8_t *, uint32_t, void *);
static void	bmi270_delay_us(uint32_t, void *);

CFATTACH_DECL_NEW(bmi270g, sizeof(struct bmi270_softc),
	bmi270_match, bmi270_attach, NULL, NULL);

static int
bmi270_match(device_t parent, cfdata_t match, void *aux)
{
	struct i2c_attach_args *ia = aux;

	return iic_compatible_match(ia, bmi270_compat);
}

static void
bmi270_attach(device_t parent, device_t self, void *aux)
{
	struct bmi270_softc *sc = device_private(self);
	struct i2c_attach_args *ia = aux;
	uint8_t chip_id;
	size_t i;
	int error;

	sc->sc_self = self;
	sc->sc_i2c = ia->ia_tag;
	sc->sc_addr = ia->ia_addr;
	sc->sc_dev.intf = BMI2_I2C_INTF;
	sc->sc_dev.intf_ptr = sc;
	sc->sc_dev.read = bmi270_i2c_read;
	sc->sc_dev.write = bmi270_i2c_write;
	sc->sc_dev.delay_us = bmi270_delay_us;
	sc->sc_dev.read_write_len = BMI270_I2C_READ_WRITE_LEN;
	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_NONE);

	/* The firmware load takes a second, so leave it to the first reading. */
	error = bmi270_exec(sc, I2C_OP_READ_WITH_STOP, BMI2_CHIP_ID_ADDR,
	    &chip_id, sizeof(chip_id));
	if (error != 0) {
		aprint_error(": cannot read the chip ID: %d\n", error);
		return;
	}
	if (chip_id != BMI270_CHIP_ID) {
		aprint_error(": unknown chip ID %#x\n", chip_id);
		return;
	}

	aprint_naive("\n");
	aprint_normal(": Bosch BMI270 accelerometer and gyroscope\n");

	sc->sc_sme = sysmon_envsys_create();
	if (sc->sc_sme == NULL) {
		aprint_error_dev(self, "couldn't create envsys device\n");
		return;
	}
	sc->sc_sme->sme_name = device_xname(self);
	sc->sc_sme->sme_cookie = sc;
	sc->sc_sme->sme_refresh = bmi270_refresh;

	for (i = 0; i < __arraycount(sc->sc_sensor); i++) {
		envsys_data_t *sensor = &sc->sc_sensor[i];

		sensor->private = i;
		sensor->units = ENVSYS_INTEGER;
		sensor->state = ENVSYS_SINVALID;
		strlcpy(sensor->desc, bmi270_sensor_desc[i],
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
		return;
	}
	if (!pmf_device_register(self, bmi270_suspend, NULL))
		aprint_error_dev(self, "couldn't establish power handler\n");
}

/* The next reading after the resume switches the sensors on. */
static bool
bmi270_suspend(device_t self, const pmf_qual_t *qual)
{
	struct bmi270_softc *sc = device_private(self);
	bool done = true;

	(void)qual;
	mutex_enter(&sc->sc_lock);
	/* Also after an error of the bus, when sc_on is not sure. */
	if (sc->sc_ready)
		done = bmi270_switch(sc, false) == BMI2_OK;
	mutex_exit(&sc->sc_lock);
	return done;
}

/*
 * The Bosch base initializer validates CHIP_ID, loads its public config, and
 * reads the gyro cross-axis calibration used by the base profile.
 */
static int8_t
bmi270_configure(struct bmi270_softc *sc)
{
	struct bmi2_sens_config config[2] = { 0 };
	int8_t result;

	result = bmi270_init(&sc->sc_dev);
	if (result == BMI2_OK) {
		config[0].type = BMI2_ACCEL;
		config[1].type = BMI2_GYRO;
		result = bmi270_get_sensor_config(config, __arraycount(config),
		    &sc->sc_dev);
	}
	if (result == BMI2_OK) {
		config[0].cfg.acc.odr = BMI2_ACC_ODR_100HZ;
		config[0].cfg.acc.range = BMI2_ACC_RANGE_2G;
		config[1].cfg.gyr.odr = BMI2_GYR_ODR_100HZ;
		config[1].cfg.gyr.range = BMI2_GYR_RANGE_2000;
		result = bmi270_set_sensor_config(config, __arraycount(config),
		    &sc->sc_dev);
	}
	return result;
}

/* The chip keeps its firmware and its settings while the sensors are off. */
static int8_t
bmi270_switch(struct bmi270_softc *sc, bool on)
{
	const uint8_t sensors[] = { BMI2_ACCEL, BMI2_GYRO };
	int8_t result;

	sc->sc_on = false;
	if (!on) {
		result = bmi270_sensor_disable(sensors, __arraycount(sensors),
		    &sc->sc_dev);
		return result != BMI2_OK ? result :
		    bmi2_set_adv_power_save(BMI2_ENABLE, &sc->sc_dev);
	}
	result = bmi2_set_adv_power_save(BMI2_DISABLE, &sc->sc_dev);
	if (result == BMI2_OK)
		result = bmi270_sensor_enable(sensors, __arraycount(sensors),
		    &sc->sc_dev);
	if (result != BMI2_OK)
		return result;
	sc->sc_on = true;
	/* The gyroscope needs up to 45 ms, then a sample takes 10 ms. */
	bmi270_delay_us(60000, sc);
	return BMI2_OK;
}

static void
bmi270_refresh(struct sysmon_envsys *sme, envsys_data_t *edata)
{
	struct bmi270_softc *sc = sme->sme_cookie;

	edata->state = ENVSYS_SINVALID;
	mutex_enter(&sc->sc_lock);
	if (device_is_active(sc->sc_self))
		bmi270_read(sc, edata);
	mutex_exit(&sc->sc_lock);
}

static void
bmi270_read(struct bmi270_softc *sc, envsys_data_t *edata)
{
	struct bmi2_sens_data data;
	int16_t raw;
	unsigned int which = (unsigned int)edata->private;
	int8_t result;

	if (which >= BMI270_NSENSORS)
		return;

	if (!sc->sc_ready) {
		/* The setup is slow and stops other sensor readers. */
		if (sc->sc_failed && (unsigned int)getticks() -
		    sc->sc_failed_at < BMI270_RETRY_SECONDS * (unsigned int)hz)
			return;
		result = bmi270_configure(sc);
		if (result != BMI2_OK) {
			sc->sc_failed = true;
			sc->sc_failed_at = (unsigned int)getticks();
			device_printf(sc->sc_self, "configuration failed: %d\n",
			    result);
			return;
		}
		sc->sc_ready = true;
	}
	if (!sc->sc_on && bmi270_switch(sc, true) != BMI2_OK)
		return;
	result = bmi2_get_sensor_data(&data, &sc->sc_dev);
	if (result != BMI2_OK)
		return;

	switch (which) {
	case BMI270_ACCEL_X:
		raw = data.acc.x;
		break;
	case BMI270_ACCEL_Y:
		raw = data.acc.y;
		break;
	case BMI270_ACCEL_Z:
		raw = data.acc.z;
		break;
	case BMI270_GYRO_X:
		raw = data.gyr.x;
		break;
	case BMI270_GYRO_Y:
		raw = data.gyr.y;
		break;
	case BMI270_GYRO_Z:
		raw = data.gyr.z;
		break;
	default: return;
	}
	edata->value_cur = which <= BMI270_ACCEL_Z ?
	    bmi270_accel_um_s2(raw) : bmi270_gyro_mdps(raw);
	edata->state = ENVSYS_SVALID;
}

/*
 * Take the bus only for one operation, so that the firmware load does not stop
 * the other devices on it.
 */
static int
bmi270_exec(struct bmi270_softc *sc, i2c_op_t op, uint8_t reg, void *data,
    size_t len)
{
	int error;

	error = iic_acquire_bus(sc->sc_i2c, 0);
	if (error != 0)
		return error;
	error = iic_exec(sc->sc_i2c, op, sc->sc_addr, &reg, sizeof(reg), data,
	    len, 0);
	iic_release_bus(sc->sc_i2c, 0);
	return error;
}

static int8_t
bmi270_i2c_read(uint8_t reg, uint8_t *data, uint32_t len, void *arg)
{
	struct bmi270_softc *sc = arg;
	int error;

	if (data == NULL || len == 0)
		return BMI2_E_NULL_PTR;
	error = bmi270_exec(sc, I2C_OP_READ_WITH_STOP, reg, data, len);
	return error == 0 ? BMI2_INTF_RET_SUCCESS : BMI2_E_COM_FAIL;
}

static int8_t
bmi270_i2c_write(uint8_t reg, const uint8_t *data, uint32_t len, void *arg)
{
	struct bmi270_softc *sc = arg;
	int error;

	if (data == NULL || len == 0)
		return BMI2_E_NULL_PTR;
	error = bmi270_exec(sc, I2C_OP_WRITE_WITH_STOP, reg, __UNCONST(data),
	    len);
	return error == 0 ? BMI2_INTF_RET_SUCCESS : BMI2_E_COM_FAIL;
}

static void
bmi270_delay_us(uint32_t period, void *arg)
{
	(void)arg;
	/* Round up, and add the part of the current tick that is gone. */
	if (!cold && period >= 1000)
		kpause("bmi270", false,
		    (int)howmany((uint64_t)period * hz, 1000000) + 1, NULL);
	else
		delay(period);
}
