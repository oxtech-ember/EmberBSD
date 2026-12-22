/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/*
 * Origin: EmberBSD (AI-assisted); opt-in A133 operating points.
 *
 * The vendor table gives one voltage column per speed class
 * ("opp-microvolt-<class>").  Points without a voltage for this chip's
 * class are not used.  Points above 1008 MHz also need a known class and
 * calibrated thermal sensors.  A chip with an unknown speed code uses the
 * "a3" column, which has the highest voltages up to 1008 MHz.
 *
 * A boot keeps the rate and the voltage that the boot loader set.  Userland
 * selects another point with machdep.cpufreq.  A power cycle returns to the
 * boot rate.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/fdt_opp.h>

#include <arm/sunxi/sun50i_a133_speed.h>
#include <arm/sunxi/sun50i_a133_ths.h>

static char a133_cpufreq_prop[sizeof("opp-microvolt-a0")];
static bool a133_cpufreq_known;

/* Read the class once; cpufreq_dt calls this under its table lock. */
static bool
a133_cpufreq_init(void)
{
	char name[A133_CLASS_LEN];
	uint32_t raw[4];
	int error;

	if (a133_cpufreq_prop[0] != '\0')
		return true;

	error = sun50i_a133_speed_class(name, &a133_cpufreq_known, raw);
	if (error != 0) {
		printf("a133 cpufreq: cannot read the speed class: %d\n",
		    error);
		return false;
	}
	snprintf(a133_cpufreq_prop, sizeof(a133_cpufreq_prop),
	    "opp-microvolt-%s",
	    sun50i_a133_opp_column(name, a133_cpufreq_known));
	printf("a133 cpufreq: class %s%s (speed %#x, bin %#x, ver %u)\n",
	    name, a133_cpufreq_known ? "" : " not known, using a3",
	    raw[0] & 0xffff, raw[1] & 0xffff, raw[3] & 7);
	return true;
}

static bool
a133_cpufreq_opp_supported(const int opp_table, const int opp_node)
{
	uint64_t opp_hz;

	if (!a133_cpufreq_init() ||
	    of_getprop_uint64(opp_node, "opp-hz", &opp_hz) != 0)
		return false;
	return sun50i_a133_opp_allowed(opp_hz,
	    of_hasprop(opp_node, a133_cpufreq_prop), a133_cpufreq_known,
	    sun50i_a133_ths_ready());
}

static const char *
a133_cpufreq_opp_microvolt(const int opp_table)
{

	return a133_cpufreq_prop;
}

FDT_OPP_MICROVOLT(sun50i_a133, "allwinner,sun50i-operating-points",
    a133_cpufreq_opp_supported, a133_cpufreq_opp_microvolt, true);
