/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * GalaxyCore GC2145 and GC02M1 sensors.  Both have 8-bit registers, select a
 * page with register 0xfe and give their identifier in 0xf0 and 0xf1.
 *
 * The GC2145 mode table is an unchanged Apache-2.0 file from Espressif, see
 * sys/external/apache2/esp-cam-sensor/README.  There is no GC02M1 table: the
 * only ones known are under the GPL.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/systm.h>

#include <dev/i2c/gcmipi.h>

/* The names that the Espressif table uses. */
typedef struct gcmipi_reg gc2145_reginfo_t;
#include <external/apache2/esp-cam-sensor/dist/gc2145/gc2145_regs.h>
#include <external/apache2/esp-cam-sensor/dist/gc2145/gc2145_mipi_1lane_24Minput_1600x1200_rgb565_le_7fps.h>
__CTASSERT(GC2145_REG_DELAY == GCMIPI_DELAY);

#define GC_PAGE		0xfe
#define GC_ID_HIGH	0xf0
#define GC_ID_LOW	0xf1

/* Page 3 gates the MIPI output of the GC2145. */
static const struct gcmipi_reg gc2145_start[] = {
	{ GC_PAGE, 0x03 }, { 0x10, 0x94 }, { GC_PAGE, 0x00 }
};
static const struct gcmipi_reg gc2145_stop[] = {
	{ GC_PAGE, 0x03 }, { 0x10, 0x84 }, { GC_PAGE, 0x00 }
};

/* The table selects RGB565; the receiver takes YUYV. */
static const struct gcmipi_reg gc2145_yuyv[] = {
	{ GC_PAGE, 0x00 }, { GC2145_REG_P0_OUTPUT_FORMAT, 0x02 }
};

static const struct gcmipi_reg gc02m1_start[] = {
	{ GC_PAGE, 0x00 }, { 0x3e, 0x90 }
};
static const struct gcmipi_reg gc02m1_stop[] = {
	{ GC_PAGE, 0x00 }, { 0x3e, 0x00 }
};

/* A sensor without a mode table can be identified but not streamed. */
const struct gcmipi_sensor gcmipi_gc2145 = {
	.name = "GC2145",
	.chip_id = 0x2145,
	.width = 1600,
	.height = 1200,
	.output = GCMIPI_YUYV,
	.run_level = 0,
	.mode = gc2145_mipi_1lane_24Minput_1600x1200_rgb565_le_7fps,
	.mode_len = __arraycount(
	    gc2145_mipi_1lane_24Minput_1600x1200_rgb565_le_7fps),
	.adapt = gc2145_yuyv,
	.adapt_len = __arraycount(gc2145_yuyv),
	.start = gc2145_start,
	.start_len = __arraycount(gc2145_start),
	.stop = gc2145_stop,
	.stop_len = __arraycount(gc2145_stop),
};

const struct gcmipi_sensor gcmipi_gc02m1 = {
	.name = "GC02M1",
	.chip_id = 0x02e0,
	.width = 1600,
	.height = 1200,
	.output = GCMIPI_RAW10,
	.run_level = 1,
	.start = gc02m1_start,
	.start_len = __arraycount(gc02m1_start),
	.stop = gc02m1_stop,
	.stop_len = __arraycount(gc02m1_stop),
};

static int
gcmipi_read(i2c_tag_t tag, i2c_addr_t addr, uint8_t reg, uint8_t *val)
{

	return iic_exec(tag, I2C_OP_READ_WITH_STOP, addr, &reg, 1, val, 1, 0);
}

/*
 * The value goes in the data argument: iic_exec(9) sends no STOP condition
 * for a write that has all its bytes in the command argument.
 */
static int
gcmipi_write(i2c_tag_t tag, i2c_addr_t addr, const struct gcmipi_reg *regs,
    size_t len)
{
	size_t i;
	int error;

	error = iic_acquire_bus(tag, 0);
	if (error != 0)
		return error;
	for (i = 0; i < len; i++) {
		uint8_t val = regs[i].val;

		if (regs[i].reg == GCMIPI_DELAY) {
			kpause("gcmipi", false, mstohz(regs[i].val) + 1,
			    NULL);
			continue;
		}
		error = iic_exec(tag, I2C_OP_WRITE_WITH_STOP, addr,
		    &regs[i].reg, 1, &val, 1, 0);
		if (error != 0)
			break;
	}
	iic_release_bus(tag, 0);
	return error;
}

int
gcmipi_read_id(i2c_tag_t tag, i2c_addr_t addr, uint16_t *id)
{
	static const struct gcmipi_reg page0 = { GC_PAGE, 0x00 };
	uint8_t high, low;
	int error;

	error = gcmipi_write(tag, addr, &page0, 1);
	if (error != 0)
		return error;
	error = iic_acquire_bus(tag, 0);
	if (error != 0)
		return error;
	error = gcmipi_read(tag, addr, GC_ID_HIGH, &high);
	if (error == 0)
		error = gcmipi_read(tag, addr, GC_ID_LOW, &low);
	iic_release_bus(tag, 0);
	if (error == 0)
		*id = (high << 8) | low;
	return error;
}

int
gcmipi_configure(i2c_tag_t tag, i2c_addr_t addr,
    const struct gcmipi_sensor *sensor)
{
	int error;

	if (sensor->mode == NULL)
		return ENOTSUP;
	error = gcmipi_write(tag, addr, sensor->mode, sensor->mode_len);
	if (error == 0 && sensor->adapt != NULL)
		error = gcmipi_write(tag, addr, sensor->adapt,
		    sensor->adapt_len);
	if (error != 0)
		return error;
	/* A mode table can leave the output running. */
	return gcmipi_set_stream(tag, addr, sensor, false);
}

int
gcmipi_set_stream(i2c_tag_t tag, i2c_addr_t addr,
    const struct gcmipi_sensor *sensor, bool enable)
{

	if (enable)
		return gcmipi_write(tag, addr, sensor->start,
		    sensor->start_len);
	return gcmipi_write(tag, addr, sensor->stop, sensor->stop_len);
}
