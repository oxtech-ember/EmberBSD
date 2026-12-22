/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The EmberBSD Project. */
/* Host model; the runner substitutes unmodified production functions. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BMI2_OK 0
#define BMI2_E_NULL_PTR (-1)
#define BMI2_E_COM_FAIL (-2)
#define BMI2_INTF_RET_SUCCESS 0
#define BMI2_ACCEL 0
#define BMI2_GYRO 1
#define BMI2_ACC_ODR_100HZ 8
#define BMI2_GYR_ODR_100HZ 8
#define BMI2_ACC_RANGE_2G 0
#define BMI2_GYR_RANGE_2000 0
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#define __UNCONST(a) ((void *)(uintptr_t)(a))
#define howmany(x, y) (((x) + ((y) - 1)) / (y))
#define device_printf(...) ((void)errors++)

typedef void *device_t;
typedef void *i2c_tag_t;
typedef int i2c_addr_t;
typedef enum { I2C_OP_READ_WITH_STOP, I2C_OP_WRITE_WITH_STOP } i2c_op_t;
struct bmi2_dev { void *intf_ptr; };
struct axes { int16_t x, y, z; };
struct bmi2_sens_data { struct axes acc, gyr; };
struct bmi2_sens_config {
	uint8_t type;
	struct { struct { int odr, range; } acc, gyr; } cfg;
};
enum { ENVSYS_SVALID, ENVSYS_SINVALID };
struct sysmon_envsys { void *sme_cookie; };
typedef struct { uintptr_t private; int state, value_cur; } envsys_data_t;

static int errors, inits, enables, reads, init_result, cold, hz = 100;
static int bus_owned, bus_error, exec_error, pauses, paused_ticks, delays;
static size_t last_len;

static int now;
static int getticks(void) { return now; }
static int
kpause(const char *name, bool intr, int ticks, void *lock)
{
	(void)name;
	(void)intr;
	(void)lock;
	assert(!cold && !bus_owned);
	pauses++;
	paused_ticks = ticks;
	return 0;
}
static void delay(unsigned int us) { (void)us; delays++; }
static int
iic_acquire_bus(i2c_tag_t tag, int flags)
{
	(void)tag;
	(void)flags;
	assert(!bus_owned);
	if (bus_error == 0)
		bus_owned = 1;
	return bus_error;
}
static void
iic_release_bus(i2c_tag_t tag, int flags)
{
	(void)tag;
	(void)flags;
	assert(bus_owned);
	bus_owned = 0;
}
static int
iic_exec(i2c_tag_t tag, i2c_op_t op, i2c_addr_t addr, const void *cmd,
    size_t cmdlen, void *buf, size_t len, int flags)
{
	(void)tag;
	(void)op;
	(void)flags;
	assert(bus_owned && addr == 0x69 && cmd != NULL && cmdlen == 1);
	assert(buf != NULL);
	last_len = len;
	return exec_error;
}
static int8_t
bmi270_init(struct bmi2_dev *dev)
{
	(void)dev;
	assert(!bus_owned);
	inits++;
	return init_result;
}
static int8_t
bmi270_get_sensor_config(struct bmi2_sens_config *c, uint8_t n,
    struct bmi2_dev *dev)
{
	(void)dev;
	assert(n == 2 && c[0].type == BMI2_ACCEL && c[1].type == BMI2_GYRO);
	return BMI2_OK;
}
static int8_t
bmi270_set_sensor_config(struct bmi2_sens_config *c, uint8_t n,
    struct bmi2_dev *dev)
{
	(void)dev;
	assert(n == 2 && c[0].cfg.acc.odr == BMI2_ACC_ODR_100HZ);
	return BMI2_OK;
}
static int8_t
bmi270_sensor_enable(const uint8_t *s, uint8_t n, struct bmi2_dev *dev)
{
	(void)dev;
	assert(n == 2 && s[0] == BMI2_ACCEL && s[1] == BMI2_GYRO);
	enables++;
	return BMI2_OK;
}
static int8_t
bmi2_get_sensor_data(struct bmi2_sens_data *d, struct bmi2_dev *dev)
{
	(void)dev;
	assert(!bus_owned && enables == 1);
	reads++;
	*d = (struct bmi2_sens_data){ { 1, 2, 3 }, { 4, 5, 6 } };
	return BMI2_OK;
}
static int bmi270_accel_um_s2(int16_t raw) { return raw * 10; }
static int bmi270_gyro_mdps(int16_t raw) { return raw * 100; }

/* INCLUDE_PRODUCTION */

int
main(void)
{
	static const int expected[] = { 10, 20, 30, 400, 500, 600 };
	struct bmi270_softc sc = { .sc_addr = 0x69 };
	struct sysmon_envsys sme = { .sme_cookie = &sc };
	envsys_data_t sensor[BMI270_NSENSORS + 1];
	uint8_t byte = 0;
	unsigned int i;

	for (i = 0; i < __arraycount(sensor); i++)
		sensor[i] = (envsys_data_t){ .private = i,
		    .state = ENVSYS_SVALID };
	/* A failed setup is not tried again at once, also near a tick wrap. */
	now = -10;
	init_result = BMI2_E_COM_FAIL;
	for (i = 0; i < BMI270_NSENSORS; i++) {
		bmi270_refresh(&sme, &sensor[i]);
		assert(sensor[i].state == ENVSYS_SINVALID);
	}
	assert(inits == 1 && errors == 1 && reads == 0 && !sc.sc_ready);
	init_result = BMI2_OK;
	now += BMI270_RETRY_SECONDS * hz - 1;
	bmi270_refresh(&sme, &sensor[4]);
	assert(inits == 1 && sensor[4].state == ENVSYS_SINVALID);
	/* Later a reading of any one sensor sets up the chip, once. */
	now++;
	bmi270_refresh(&sme, &sensor[4]);
	assert(inits == 2 && reads == 1 && sensor[4].state == ENVSYS_SVALID);
	reads = 0;
	for (i = 0; i < BMI270_NSENSORS; i++) {
		bmi270_refresh(&sme, &sensor[i]);
		assert(sensor[i].state == ENVSYS_SVALID &&
		    sensor[i].value_cur == expected[i]);
	}
	assert(inits == 2 && enables == 1 && reads == 6 && sc.sc_ready);
	assert(pauses == 1 && paused_ticks == 7);
	bmi270_refresh(&sme, &sensor[0]);
	assert(inits == 2);
	bmi270_refresh(&sme, &sensor[BMI270_NSENSORS]);
	assert(sensor[BMI270_NSENSORS].state == ENVSYS_SINVALID);

	/* Each operation takes and releases the bus. */
	assert(bmi270_i2c_write(1, &byte, 1, &sc) == 0 && !bus_owned);
	assert(bmi270_i2c_read(1, &byte, 1, &sc) == 0 && !bus_owned);
	assert(last_len == 1);
	exec_error = 5;
	assert(bmi270_i2c_read(1, &byte, 1, &sc) == BMI2_E_COM_FAIL);
	assert(!bus_owned);
	exec_error = 0;
	bus_error = 5;
	assert(bmi270_i2c_write(1, &byte, 1, &sc) == BMI2_E_COM_FAIL);
	assert(bmi270_i2c_read(1, NULL, 1, &sc) == BMI2_E_NULL_PTR);

	/* Short waits and waits before the scheduler runs do not sleep. */
	pauses = 0;
	bmi270_delay_us(999, &sc);
	assert(pauses == 0 && delays == 1);
	bmi270_delay_us(1000, &sc);
	assert(pauses == 1 && paused_ticks == 2);
	cold = 1;
	bmi270_delay_us(20000, &sc);
	assert(pauses == 1 && delays == 2);
	return 0;
}
