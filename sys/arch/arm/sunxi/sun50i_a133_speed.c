/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Origin: EmberBSD (AI-assisted); read the A133 CPU speed class inputs.
 * The SID EFUSE and the system controller are only read.
 */

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/systm.h>

#include <arm/sunxi/sunxi_sid.h>
#include <arm/sunxi/sun50i_a133_speed.h>

extern struct bus_space arm_generic_bs_tag;

/*
 * Fill name and known.  raw receives the three SID words and the SoC
 * revision register.  Returns ENXIO until the SID driver is attached.
 */
int
sun50i_a133_speed_class(char name[A133_CLASS_LEN], bool *known,
    uint32_t raw[4])
{
	bus_space_handle_t bsh;
	int error;

	error = sunxi_sid_read(A133_SID_SPEED, &raw[0], 1);
	if (error == 0)
		error = sunxi_sid_read(A133_SID_BIN, &raw[1], 1);
	if (error == 0)
		error = sunxi_sid_read(A133_SID_PCPU, &raw[2], 1);
	if (error != 0)
		return error;

	error = bus_space_map(&arm_generic_bs_tag, A133_SYSCON_VER_ADDR,
	    sizeof(uint32_t), 0, &bsh);
	if (error != 0)
		return error;
	raw[3] = bus_space_read_4(&arm_generic_bs_tag, bsh, 0);
	bus_space_unmap(&arm_generic_bs_tag, bsh, sizeof(uint32_t));

	*known = sun50i_a133_speed_decode(raw[0], raw[1], raw[2], raw[3],
	    name);
	return 0;
}
