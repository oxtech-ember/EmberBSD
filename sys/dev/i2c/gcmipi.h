/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The EmberBSD Project
 *
 * GalaxyCore image sensors with a MIPI CSI-2 output.  This is the sensor
 * side only: identification, mode and stream control over I2C.  The capture
 * driver owns power, reset, the sensor clock and the receiver.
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

struct gcmipi_sensor {
	const char	*name;
	uint16_t	chip_id;
	/* The one mode that the driver programs, on one data lane. */
	uint32_t	width;
	uint32_t	height;
	enum gcmipi_output output;
	/* Level of the power-down pin of a running sensor. */
	int		run_level;
	const struct gcmipi_reg *mode;	/* NULL: mode not available */
	size_t		mode_len;
	/* Writes that adapt the mode table to the receiver. */
	const struct gcmipi_reg *adapt;
	size_t		adapt_len;
	const struct gcmipi_reg *start, *stop;
	size_t		start_len, stop_len;
};

extern const struct gcmipi_sensor gcmipi_gc2145, gcmipi_gc02m1;

int	gcmipi_read_id(i2c_tag_t, i2c_addr_t, uint16_t *);
int	gcmipi_configure(i2c_tag_t, i2c_addr_t, const struct gcmipi_sensor *);
int	gcmipi_set_stream(i2c_tag_t, i2c_addr_t, const struct gcmipi_sensor *,
	    bool);

#endif /* !_DEV_I2C_GCMIPI_H_ */
