/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * Run the GalaxyCore sensor code against a register model of the GC2145.
 * gcmipi-test.sh builds it from sys/dev/i2c/gcmipi.c.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef void *i2c_tag_t;
typedef uint16_t i2c_addr_t;
#define I2C_OP_READ_WITH_STOP	1
#define I2C_OP_WRITE_WITH_STOP	3
#ifndef __arraycount
#define __arraycount(a)		(sizeof(a) / sizeof((a)[0]))
#endif
#ifndef __CTASSERT
#define __CTASSERT(x)		_Static_assert(x, #x)
#endif
#define KASSERT(x)		assert_or_count(x)
#define mstohz(ms)		(ms)
#define kpause(a, b, c, d)	((void)0)

static int failures, checks;

static void
assert_or_count(int ok)
{
	if (!ok) {
		printf("FAIL: KASSERT\n");
		failures++;
	}
}

/* Four register pages, the page register and a log of the writes. */
static uint8_t chip[4][256];
static uint8_t page;
static int held, fail_at, nlog;
static struct { uint8_t page, reg, val; } wlog[2048];

static void
chip_reset(void)
{
	memset(chip, 0, sizeof(chip));
	page = 0;
	chip[0][0xb0] = 0x40;
	chip[0][0xb1] = 0x20;
	chip[0][0xb2] = 0x40;
}

static int
iic_acquire_bus(i2c_tag_t tag, int flags)
{
	(void)tag; (void)flags;
	held++;
	return 0;
}

static void
iic_release_bus(i2c_tag_t tag, int flags)
{
	(void)tag; (void)flags;
	held--;
}

static int
iic_exec(i2c_tag_t tag, int op, i2c_addr_t addr, const void *cmd,
    size_t cmdlen, void *buf, size_t len, int flags)
{
	const uint8_t reg = *(const uint8_t *)cmd;
	uint8_t *data = buf;

	(void)tag; (void)addr; (void)flags;
	if (held != 1 || cmdlen != 1 || len != 1) {
		printf("FAIL: bad transfer\n");
		failures++;
	}
	if (fail_at != 0 && --fail_at == 0)
		return EIO;
	if (op == I2C_OP_READ_WITH_STOP) {
		*data = chip[page][reg];
		return 0;
	}
	if (nlog < (int)__arraycount(wlog)) {
		wlog[nlog].page = page;
		wlog[nlog].reg = reg;
		wlog[nlog].val = *data;
		nlog++;
	}
	if (reg == 0xfe) {
		if ((*data & 0xf8) != 0) {
			chip_reset();
		} else
			page = *data & 3;
		return 0;
	}
	chip[page][reg] = *data;
	return 0;
}

#include "gcmipi.inc"

static void
check(bool ok, const char *what)
{
	checks++;
	if (ok)
		return;
	printf("FAIL: %s\n", what);
	failures++;
}

/* The place in the write log, -1 if the write did not happen. */
static int
written(uint8_t pg, uint8_t reg)
{
	int i;

	for (i = 0; i < nlog; i++)
		if (wlog[i].page == pg && wlog[i].reg == reg)
			return i;
	return -1;
}

/* What an automatic exposure leaves behind in a bright scene. */
static void
chip_aec_ran(void)
{
	chip[0][0x03] = 0x05;
	chip[0][0x04] = 0x04;
	chip[0][0xb1] = 0x14;
	chip[0][0xb2] = 0x2a;
	chip[1][0x14] = 0x5c;
}

static void
start(const struct gcmipi_mode *mode)
{
	chip_reset();
	fail_at = nlog = 0;
	check(gcmipi_configure(NULL, 0x3c, &gcmipi_gc2145, mode) == 0,
	    "configure");
	chip_aec_ran();
	nlog = 0;
}

int
main(void)
{
	const struct gcmipi_mode *mode = &gcmipi_gc2145.modes[0];
	struct gcmipi_controls def, ctl;
	struct gcmipi_state state;
	int i, n;

	gcmipi_default_controls(mode, &def);
	check(def.autoexposure == 1, "default: automatic exposure");
	check(def.exposure == 0x04e2, "default: exposure of the table");
	check(def.gain == 0x55, "default: global gain of the table");
	check(def.target == 0x7b, "default: target of the table");

	/* Manual exposure after the automatic one ran. */
	start(mode);
	ctl = (struct gcmipi_controls){ 0, 100, GCMIPI_UNSET, GCMIPI_UNSET,
	    GCMIPI_UNSET };
	ctl.gain = def.gain;
	check(gcmipi_set_controls(NULL, 0x3c, &gcmipi_gc2145, mode,
	    &ctl) == 0, "manual: write");
	check(chip[0][0xb6] == 0, "manual: automatic exposure is off");
	check(chip[0][0x03] == 0 && chip[0][0x04] == 100, "manual: lines");
	check(chip[0][0xb0] == 0x55, "manual: global gain");
	check(chip[0][0xb1] == 0x20, "manual: pre gain is neutral");
	check(chip[0][0xb2] == 0x40, "manual: post gain is neutral");
	n = written(0, 0xb6);
	check(n >= 0 && written(0, 0x03) > n && written(0, 0xb1) > n &&
	    written(0, 0xb2) > n, "manual: AEC off before its registers");
	check(page == 0, "manual: page 0 at the end");

	/* Manual without a number of lines keeps the lines. */
	start(mode);
	ctl = (struct gcmipi_controls){ 0, GCMIPI_UNSET, 0x20, GCMIPI_UNSET,
	    GCMIPI_UNSET };
	check(gcmipi_set_controls(NULL, 0x3c, &gcmipi_gc2145, mode,
	    &ctl) == 0, "manual without lines: write");
	check(written(0, 0x03) < 0 && written(0, 0x04) < 0 &&
	    chip[0][0xb1] == 0x20 && chip[0][0xb2] == 0x40,
	    "manual without lines: gains only");

	/* The automatic exposure keeps its registers. */
	for (i = 0; i < 2; i++) {
		start(mode);
		ctl = (struct gcmipi_controls){ i == 0 ? GCMIPI_UNSET : 1,
		    100, GCMIPI_UNSET, 180, GCMIPI_UNSET };
		ctl.gain = def.gain;
		check(gcmipi_set_controls(NULL, 0x3c, &gcmipi_gc2145, mode,
		    &ctl) == 0, "auto: write");
		check(chip[0][0xb6] == 1 && chip[1][0x13] == 180,
		    "auto: on, target on page 1");
		check(written(0, 0x03) < 0 && written(0, 0xb1) < 0 &&
		    written(0, 0xb2) < 0, "auto: AEC registers not written");
	}

	/* The state of a running sensor. */
	start(mode);
	check(gcmipi_get_state(NULL, 0x3c, &gcmipi_gc2145, &state) == 0,
	    "state: read");
	check(state.exposure == 1284 && state.gain == 0x55 &&
	    state.pregain == 0x14 && state.postgain == 0x2a &&
	    state.luminance == 0x5c, "state: values");
	check(page == 0 && held == 0, "state: page 0, bus free");

	/* A failed transfer at any place is reported and frees the bus. */
	/* Three page selects and six register reads. */
	for (i = 1; i <= 9; i++) {
		start(mode);
		fail_at = i;
		state.exposure = -1;
		check(gcmipi_get_state(NULL, 0x3c, &gcmipi_gc2145,
		    &state) == EIO, "state: error is returned");
		check(held == 0 && state.exposure == -1,
		    "state: bus free, no value");
	}
	/* One more transfer than it has succeeds. */
	start(mode);
	fail_at = 10;
	check(gcmipi_get_state(NULL, 0x3c, &gcmipi_gc2145, &state) == 0,
	    "state: nine transfers");
	for (i = 1; i <= 8; i++) {
		start(mode);
		fail_at = i;
		ctl = (struct gcmipi_controls){ 0, 100, 0x20, GCMIPI_UNSET,
		    GCMIPI_UNSET };
		check(gcmipi_set_controls(NULL, 0x3c, &gcmipi_gc2145, mode,
		    &ctl) == EIO && held == 0, "set: error, bus free");
	}

	check(gcmipi_get_state(NULL, 0x21, &gcmipi_gc02m1,
	    &state) == ENOTSUP, "no controls: no state");

	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
