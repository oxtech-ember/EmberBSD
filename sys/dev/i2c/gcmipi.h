/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * GalaxyCore image sensors with a MIPI CSI-2 output.  This is the sensor
 * side only: identification, mode, exposure and stream control over I2C.
 * The capture driver owns power, reset, the sensor clock and the receiver.
 */

#ifndef _DEV_I2C_GCMIPI_H_
#define _DEV_I2C_GCMIPI_H_

#include <dev/i2c/i2cvar.h>

enum gcmipi_output {
	GCMIPI_YUYV,		/* YUV 4:2:2, 8 bits, Y first */
	GCMIPI_RAW10		/* Bayer, 10 bits */
};

struct gcmipi_reg {
	uint8_t	reg;
	uint8_t	val;
};

/* In a mode table this register is a delay of val milliseconds. */
#define GCMIPI_DELAY	0xff

/* One picture size on one data lane. */
struct gcmipi_mode {
	uint32_t	width;
	uint32_t	height;
	const struct gcmipi_reg *regs;	/* NULL: mode not available */
	size_t		len;
};

/*
 * Exposure and gain.  A member with GCMIPI_UNSET keeps what the mode table
 * sets.  The sensor forgets all of this when it loses power or takes a mode.
 * Without autoexposure the two gains that autoexposure drives are neutral.
 */
#define GCMIPI_UNSET	(-1)

struct gcmipi_controls {
	int	autoexposure;	/* 0 or 1 */
	int	exposure;	/* lines, used without autoexposure */
	int	gain;		/* global gain register */
	int	target;		/* luminance that autoexposure aims at */
	int	backlight;	/* 1: measure the centre of the picture only */
};

/* What a running sensor uses. */
struct gcmipi_state {
	int	exposure;	/* lines */
	int	gain;		/* global gain register */
	int	pregain;	/* driven by autoexposure */
	int	postgain;	/* driven by autoexposure */
	int	luminance;	/* average that the sensor measures */
};

struct gcmipi_sensor {
	const char	*name;
	uint16_t	chip_id;
	/* The modes that the driver programs.  The first one is default. */
	const struct gcmipi_mode *modes;
	size_t		nmodes;
	enum gcmipi_output output;
	/* Level of the power-down pin of a running sensor. */
	int		run_level;
	/* The sensor has the GC2145 exposure and gain registers. */
	bool		has_controls;
	/* Writes that adapt the mode table to the receiver. */
	const struct gcmipi_reg *adapt;
	size_t		adapt_len;
	const struct gcmipi_reg *start, *stop;
	size_t		start_len, stop_len;
};

extern const struct gcmipi_sensor gcmipi_gc2145, gcmipi_gc02m1;

int	gcmipi_read_id(i2c_tag_t, i2c_addr_t, uint16_t *);
int	gcmipi_configure(i2c_tag_t, i2c_addr_t, const struct gcmipi_sensor *,
	    const struct gcmipi_mode *);
int	gcmipi_set_stream(i2c_tag_t, i2c_addr_t, const struct gcmipi_sensor *,
	    bool);

/* The controls that a mode table sets. */
void	gcmipi_default_controls(const struct gcmipi_mode *,
	    struct gcmipi_controls *);
/* Write the controls to a configured sensor. */
int	gcmipi_set_controls(i2c_tag_t, i2c_addr_t,
	    const struct gcmipi_sensor *, const struct gcmipi_mode *,
	    const struct gcmipi_controls *);
/* Read what a configured sensor uses now. */
int	gcmipi_get_state(i2c_tag_t, i2c_addr_t,
	    const struct gcmipi_sensor *, struct gcmipi_state *);

#endif /* !_DEV_I2C_GCMIPI_H_ */
