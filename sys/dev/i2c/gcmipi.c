/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * GalaxyCore GC2145 and GC02M1 sensors.  Both have 8-bit registers, select a
 * page with register 0xfe and give their identifier in 0xf0 and 0xf1.
 *
 * The GC2145 mode tables are unchanged Apache-2.0 files from Espressif, see
 * sys/external/apache2/esp-cam-sensor/README.  There is no GC02M1 table: the
 * only ones known are under the GPL.
 *
 * The exposure and gain registers of the GC2145 are those of its datasheet,
 * "GC2145 CSP DataSheet" V1.0.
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
#include <external/apache2/esp-cam-sensor/dist/gc2145/gc2145_mipi_1lane_24Minput_800x600_rgb565_le_30fps.h>
__CTASSERT(GC2145_REG_DELAY == GCMIPI_DELAY);

#define GC_PAGE		0xfe
#define GC_ID_HIGH	0xf0
#define GC_ID_LOW	0xf1

/* GC2145, page 0. */
#define GC_EXPOSURE_HIGH	0x03	/* lines, bits 12:8 */
#define GC_EXPOSURE_LOW		0x04
#define GC_GLOBAL_GAIN		0xb0	/* 4.4 fixed point */
/* The AEC drives these.  A program can set them while the AEC is off. */
#define GC_AUTO_PREGAIN		0xb1
#define GC_AUTO_POSTGAIN	0xb2
#define GC_AUTO_PREGAIN_RESET	0x20
#define GC_AUTO_POSTGAIN_RESET	0x40
#define GC_AEC_ENABLE		0xb6
/* GC2145, page 1. */
#define GC_AEC_WINDOW		0x01	/* x1, x2, y1, y2, units of 8 pixels */
#define GC_AEC_CENTRE		0x05	/* the same for the centre window */
#define GC_AEC_TARGET		0x13
#define GC_AEC_LUMINANCE	0x14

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
#define GC_MODE(w, h, table) \
	{ .width = (w), .height = (h), .regs = (table), \
	  .len = __arraycount(table) }

/* 800x600 runs at 30 frames a second, 1600x1200 at 7 to 8. */
static const struct gcmipi_mode gc2145_modes[] = {
	GC_MODE(800, 600,
	    gc2145_mipi_1lane_24Minput_800x600_rgb565_le_30fps),
	GC_MODE(1600, 1200,
	    gc2145_mipi_1lane_24Minput_1600x1200_rgb565_le_7fps),
};

const struct gcmipi_sensor gcmipi_gc2145 = {
	.name = "GC2145",
	.chip_id = 0x2145,
	.modes = gc2145_modes,
	.nmodes = __arraycount(gc2145_modes),
	.output = GCMIPI_YUYV,
	.run_level = 0,
	.has_controls = true,
	.adapt = gc2145_yuyv,
	.adapt_len = __arraycount(gc2145_yuyv),
	.start = gc2145_start,
	.start_len = __arraycount(gc2145_start),
	.stop = gc2145_stop,
	.stop_len = __arraycount(gc2145_stop),
};

static const struct gcmipi_mode gc02m1_modes[] = {
	{ .width = 1600, .height = 1200 }
};

const struct gcmipi_sensor gcmipi_gc02m1 = {
	.name = "GC02M1",
	.chip_id = 0x02e0,
	.modes = gc02m1_modes,
	.nmodes = __arraycount(gc02m1_modes),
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
    const struct gcmipi_sensor *sensor, const struct gcmipi_mode *mode)
{
	int error;

	if (mode->regs == NULL)
		return ENOTSUP;
	error = gcmipi_write(tag, addr, mode->regs, mode->len);
	if (error == 0 && sensor->adapt != NULL)
		error = gcmipi_write(tag, addr, sensor->adapt,
		    sensor->adapt_len);
	if (error != 0)
		return error;
	/* A mode table can leave the output running. */
	return gcmipi_set_stream(tag, addr, sensor, false);
}

/* The value that the last write of a mode table gives to a register. */
static int
gcmipi_table_value(const struct gcmipi_mode *mode, uint8_t page, uint8_t reg)
{
	uint8_t now = 0;
	int value = GCMIPI_UNSET;
	size_t i;

	for (i = 0; i < mode->len; i++) {
		if (mode->regs[i].reg == GCMIPI_DELAY)
			continue;
		if (mode->regs[i].reg == GC_PAGE)
			/* 0xf0 and such are resets, on page 0. */
			now = (mode->regs[i].val & 0xf8) != 0 ?
			    0 : mode->regs[i].val;
		else if (mode->regs[i].reg == reg && now == page)
			value = mode->regs[i].val;
	}
	return value;
}

void
gcmipi_default_controls(const struct gcmipi_mode *mode,
    struct gcmipi_controls *ctl)
{

	ctl->autoexposure = gcmipi_table_value(mode, 0, GC_AEC_ENABLE);
	ctl->exposure = gcmipi_table_value(mode, 0, GC_EXPOSURE_HIGH) << 8 |
	    gcmipi_table_value(mode, 0, GC_EXPOSURE_LOW);
	ctl->gain = gcmipi_table_value(mode, 0, GC_GLOBAL_GAIN);
	ctl->target = gcmipi_table_value(mode, 1, GC_AEC_TARGET);
	ctl->backlight = 0;
}

/* Append a write of value.  GCMIPI_UNSET keeps the register. */
static size_t
gcmipi_add(struct gcmipi_reg *list, size_t n, uint8_t reg, int value)
{

	if (value == GCMIPI_UNSET)
		return n;
	list[n].reg = reg;
	list[n].val = value;
	return n + 1;
}

int
gcmipi_set_controls(i2c_tag_t tag, i2c_addr_t addr,
    const struct gcmipi_sensor *sensor, const struct gcmipi_mode *mode,
    const struct gcmipi_controls *ctl)
{
	struct gcmipi_reg list[16];
	const uint8_t window = ctl->backlight == 1 ?
	    GC_AEC_CENTRE : GC_AEC_WINDOW;
	size_t n = 0;
	int i;

	if (!sensor->has_controls)
		return ENOTSUP;

	n = gcmipi_add(list, n, GC_PAGE, 1);
	n = gcmipi_add(list, n, GC_AEC_TARGET, ctl->target != GCMIPI_UNSET ?
	    ctl->target : gcmipi_table_value(mode, 1, GC_AEC_TARGET));
	/* The measure window becomes the centre window of the table. */
	if (ctl->backlight != GCMIPI_UNSET)
		for (i = 0; i < 4; i++)
			n = gcmipi_add(list, n, GC_AEC_WINDOW + i,
			    gcmipi_table_value(mode, 1, window + i));
	n = gcmipi_add(list, n, GC_PAGE, 0);
	n = gcmipi_add(list, n, GC_AEC_ENABLE,
	    ctl->autoexposure != GCMIPI_UNSET ? ctl->autoexposure :
	    gcmipi_table_value(mode, 0, GC_AEC_ENABLE));
	if (ctl->autoexposure == 0) {
		if (ctl->exposure != GCMIPI_UNSET) {
			n = gcmipi_add(list, n, GC_EXPOSURE_HIGH,
			    ctl->exposure >> 8);
			n = gcmipi_add(list, n, GC_EXPOSURE_LOW,
			    ctl->exposure & 0xff);
		}
		/* Else the manual picture depends on what the AEC left. */
		n = gcmipi_add(list, n, GC_AUTO_PREGAIN,
		    GC_AUTO_PREGAIN_RESET);
		n = gcmipi_add(list, n, GC_AUTO_POSTGAIN,
		    GC_AUTO_POSTGAIN_RESET);
	}
	n = gcmipi_add(list, n, GC_GLOBAL_GAIN, ctl->gain);
	KASSERT(n <= __arraycount(list));
	return gcmipi_write(tag, addr, list, n);
}

int
gcmipi_get_state(i2c_tag_t tag, i2c_addr_t addr,
    const struct gcmipi_sensor *sensor, struct gcmipi_state *state)
{
	static const struct gcmipi_reg page0 = { GC_PAGE, 0x00 };
	static const struct gcmipi_reg page1 = { GC_PAGE, 0x01 };
	static const uint8_t regs[] = { GC_EXPOSURE_HIGH, GC_EXPOSURE_LOW,
	    GC_GLOBAL_GAIN, GC_AUTO_PREGAIN, GC_AUTO_POSTGAIN };
	uint8_t val[__arraycount(regs)], luminance = 0;
	size_t i;
	int error, restore;

	if (!sensor->has_controls)
		return ENOTSUP;
	error = gcmipi_write(tag, addr, &page0, 1);
	if (error != 0)
		return error;
	error = iic_acquire_bus(tag, 0);
	if (error != 0)
		return error;
	for (i = 0; i < __arraycount(regs) && error == 0; i++)
		error = gcmipi_read(tag, addr, regs[i], &val[i]);
	iic_release_bus(tag, 0);
	if (error != 0)
		return error;

	error = gcmipi_write(tag, addr, &page1, 1);
	if (error == 0) {
		error = iic_acquire_bus(tag, 0);
		if (error == 0) {
			error = gcmipi_read(tag, addr, GC_AEC_LUMINANCE,
			    &luminance);
			iic_release_bus(tag, 0);
		}
	}
	/* Page 0 is what the other functions expect. */
	restore = gcmipi_write(tag, addr, &page0, 1);
	if (error == 0)
		error = restore;
	if (error == 0) {
		state->exposure = (val[0] & 0x1f) << 8 | val[1];
		state->gain = val[2];
		state->pregain = val[3];
		state->postgain = val[4];
		state->luminance = luminance;
	}
	return error;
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
