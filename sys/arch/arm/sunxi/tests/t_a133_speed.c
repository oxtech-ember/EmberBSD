/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/* Origin: EmberBSD; checks for the A133 CPU speed class rules. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef unsigned int u_int;

#include "../sun50i_a133_speed.h"

static void
is(uint32_t speed, uint32_t bin, uint32_t pcpu, uint32_t rev,
    const char *want, bool want_known)
{
	char name[A133_CLASS_LEN];
	const bool known = sun50i_a133_speed_decode(speed, bin, pcpu, rev,
	    name);

	if (strcmp(name, want) != 0 || known != want_known) {
		printf("speed %#x bin %#x pcpu %#x rev %u: %s/%d, want %s/%d\n",
		    speed, bin, pcpu, rev, name, known, want, want_known);
		assert(0);
	}
}

int
main(void)
{
	/* Default family "a": bin picks the column, revision shifts it. */
	is(0x0400, 0x0000, 0, 0, "a0", true);
	is(0x0400, 0x2000, 0, 0, "a1", true);
	is(0x0400, 0x4000, 0, 3, "a2", true);
	is(0x0400, 0x0000, 0, 1, "a3", true);
	is(0x0400, 0x2000, 0, 5, "a4", true);
	is(0x0400, 0x4000, 0, 2, "a5", true);
	/* a6 needs a new revision and both current readings. */
	is(0x0400, 0x4000 | 260, 2900, 1, "a6", true);
	is(0x0400, 0x4000 | 359, 2900, 1, "a6", true);
	is(0x0400, 0x4000 | 360, 2900, 1, "a5", true);
	is(0x0400, 0x4000 | 300, 2899, 1, "a5", true);
	is(0x0400, 0x4000 | 300, 2900, 0, "a2", true);
	/* An old part with these readings is forced to a0. */
	is(0x0400, 0x4000 | 84, 3099, 0, "a0", true);
	is(0x0400, 0x4000 | 84, 3100, 0, "a2", true);
	is(0x0400, 0x4000 | 83, 3000, 4, "a2", true);
	is(0x0400, 0x4000 | 100, 3000, 1, "a5", true);
	/* High-speed family "b". */
	is(0x2000, 0x0000, 0, 0, "b0", true);
	is(0x2000, 0x4000, 0, 0, "b1", true);
	is(0x1400, 0x0000, 0, 1, "b2", true);
	is(0x0200, 0x4000, 0, 6, "b3", true);
	/* 0x0800 may become c0; 0x8000 is always c0. */
	is(0x0800, 0x4000, 0, 0, "b1", true);
	is(0x0800, 0x4000 | 140, 3051, 1, "c0", true);
	is(0x0800, 0x4000 | 240, 3051, 1, "b3", true);
	is(0x0800, 0x4000 | 140, 3050, 1, "b3", true);
	is(0x8000, 0x0000, 0, 0, "c0", true);
	/* An unknown code keeps the family "a" name but is not trusted. */
	is(0x0000, 0x0000, 0, 1, "a3", false);
	is(0x9999, 0x4000, 0, 0, "a2", false);
	/* Only the low 16 bits of the speed word count. */
	is(0x12342000, 0, 0, 0, "b0", true);
	/* Operating points: column and cap. */
	assert(strcmp(sun50i_a133_opp_column("b1", true), "b1") == 0);
	assert(strcmp(sun50i_a133_opp_column("a0", false), "a3") == 0);
	assert(sun50i_a133_opp_allowed(1008000000, true, false, false));
	assert(!sun50i_a133_opp_allowed(1200000000, true, false, true));
	assert(!sun50i_a133_opp_allowed(1200000000, true, true, false));
	assert(sun50i_a133_opp_allowed(1608000000, true, true, true));
	assert(!sun50i_a133_opp_allowed(408000000, false, true, true));
	puts("PASS: A133 CPU speed class");
	return 0;
}
