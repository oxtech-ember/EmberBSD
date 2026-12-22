/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD; checks for the A133 thermal sensor math. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef unsigned int u_int;

#include "../sun50i_a133_ths.h"

int
main(void)
{
	uint32_t efuse[2], cdata;

	assert(sun50i_a133_ths_temp(2048) == 187744 - 137625 + 8000);
	/* Hotter parts give smaller codes. */
	assert(sun50i_a133_ths_temp(1600) > sun50i_a133_ths_temp(1700));

	/* A sensor that read the factory temperature needs no shift. */
	efuse[0] = 300 | (2347U << 16);
	efuse[1] = 2347U | (2200U << 16);
	assert(sun50i_a133_ths_cdata(efuse, 0, &cdata) && cdata == 0x800);
	assert(sun50i_a133_ths_cdata(efuse, 1, &cdata) && cdata == 0x800);
	/* This one read hotter than the factory: its offset goes down. */
	assert(sun50i_a133_ths_cdata(efuse, 2, &cdata) && cdata < 0x800);
	assert(!sun50i_a133_ths_cdata(efuse, 3, &cdata));

	/* No calibration data: keep the hardware default. */
	efuse[0] = 0;
	assert(!sun50i_a133_ths_cdata(efuse, 0, &cdata));
	efuse[0] = 300;
	assert(!sun50i_a133_ths_cdata(efuse, 0, &cdata));
	puts("PASS: A133 thermal sensor math");
	return 0;
}
