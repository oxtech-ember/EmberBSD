/* $NetBSD: cpufreq_dt.c,v 1.21 2026/10/17 21:04:44 yurix Exp $ */

/*-
 * Copyright (c) 2015-2017 Jared McNeill <jmcneill@invisible.ca>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 * AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#ifdef _KERNEL_OPT
#include "opt_cpu_governor.h"
#endif

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: cpufreq_dt.c,v 1.21 2026/10/17 21:04:44 yurix Exp $");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/inttypes.h>
#include <sys/kmem.h>
#include <sys/bus.h>
#include <sys/atomic.h>
#include <sys/xcall.h>
#include <sys/sysctl.h>
#include <sys/queue.h>
#include <sys/once.h>
#include <sys/cpu.h>
#ifdef CPU_GOVERNOR
#include <sys/cpugov.h>
#endif

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/fdt_opp.h>

struct cpufreq_dt_table {
	int			phandle;
	TAILQ_ENTRY(cpufreq_dt_table) next;
};

static TAILQ_HEAD(, cpufreq_dt_table) cpufreq_dt_tables =
    TAILQ_HEAD_INITIALIZER(cpufreq_dt_tables);
static kmutex_t cpufreq_dt_tables_lock;

struct cpufreq_dt_opp {
	u_int			freq_khz;
	u_int			voltage_target_uv;
	u_int			voltage_min_uv;
	u_int			voltage_max_uv;
	u_int			latency_ns;
	uint64_t		time_us;	/* at this rate since attach */
};

struct cpufreq_dt_softc {
	device_t		sc_dev;
	int			sc_phandle;
	struct clk		*sc_clk;
	struct fdtbus_regulator	*sc_supply;

	struct cpufreq_dt_opp	*sc_opp;
	ssize_t			sc_nopp;

	u_int			sc_freq_target;
	u_int			sc_freq_idle;	/* 0: no load governor */
	bool			sc_freq_lowered;	/* by the governor */
	bool			sc_freq_throttle;
	bool			sc_keep_boot_rate;

	u_int			sc_busy;

	u_int			sc_time_khz;	/* rate being counted */
	uint64_t		sc_time_since;	/* us of uptime */

	char			*sc_freq_available;
	int			sc_node_target;
	int			sc_node_current;
	int			sc_node_available;
	int			sc_node_idle;

	uint32_t		*sc_cpus;
	u_int			sc_ncpu;
	struct cpufreq_dt_table	sc_table;
};

#ifndef __HAVE_ATOMIC64_LOADSTORE
static void
cpufreq_dt_change_cb(void *arg1, void *arg2)
{
	struct cpufreq_dt_softc * const sc = arg1;
	struct cpu_info *ci = curcpu();

	for (u_int i = 0; i < sc->sc_ncpu; i++)
		if (sc->sc_cpus[i] == cpu_index(ci))
			ci->ci_data.cpu_cc_freq = *(const u_int *)arg2;
}
#endif

/*
 * Add the time since the last change to the point of the rate that ran, and
 * start to count the new rate.  The caller holds sc_busy.
 */
static void
cpufreq_dt_count_time(struct cpufreq_dt_softc *sc, u_int khz)
{
	struct timeval tv;
	ssize_t n;

	microuptime(&tv);
	const uint64_t now = (uint64_t)tv.tv_sec * 1000000 + tv.tv_usec;

	for (n = 0; n < sc->sc_nopp; n++) {
		/* A clock can report a rate that is rounded down. */
		if (sc->sc_opp[n].freq_khz - sc->sc_time_khz <= 1000) {
			sc->sc_opp[n].time_us += now - sc->sc_time_since;
			break;
		}
	}
	sc->sc_time_khz = khz;
	sc->sc_time_since = now;
}

static int
cpufreq_dt_set_rate(struct cpufreq_dt_softc *sc, u_int freq_khz)
{
	struct cpufreq_dt_opp *opp = NULL;
	u_int old_rate, new_rate, old_uv, target_uv, min_uv, max_uv;
	int error;
	ssize_t n;

	for (n = 0; n < sc->sc_nopp; n++)
		if (sc->sc_opp[n].freq_khz == freq_khz) {
			opp = &sc->sc_opp[n];
			break;
		}
	if (opp == NULL)
		return EINVAL;

	old_rate = clk_get_rate(sc->sc_clk);
	new_rate = freq_khz * 1000;
	target_uv = opp->voltage_target_uv;
	min_uv = opp->voltage_min_uv;
	max_uv = opp->voltage_max_uv;

	if (old_rate == new_rate)
		return 0;

	if (sc->sc_supply != NULL) {
		error = fdtbus_regulator_get_voltage(sc->sc_supply, &old_uv);
		if (error != 0)
			return error;

		if (target_uv > old_uv) {
			error = fdtbus_regulator_set_voltage_triple(
			    sc->sc_supply, target_uv, min_uv, max_uv);
			if (error != 0)
				return error;
		}
	}

	error = clk_set_rate(sc->sc_clk, new_rate);
	const u_int latency_us = howmany(opp->latency_ns, 1000);
	if (latency_us > 0)
		delay(latency_us);

	/* A failed transition can still change the clock divider. */
	u_int rate = clk_get_rate(sc->sc_clk);
	if (rate == 0)
		return error != 0 ? error : EIO;
	if (rate != old_rate) {
		cpufreq_dt_count_time(sc, rate / 1000);
#ifdef __HAVE_ATOMIC64_LOADSTORE
		for (u_int i = 0; i < sc->sc_ncpu; i++) {
			struct cpu_info *ci = cpu_lookup(sc->sc_cpus[i]);
			atomic_store_relaxed(&ci->ci_data.cpu_cc_freq,
			    (uint64_t)rate);
		}
#else
		xc_wait(xc_broadcast(0, cpufreq_dt_change_cb, sc, &rate));
#endif
		pmf_event_inject(NULL, PMFE_SPEED_CHANGED);
	}
	if (error != 0)
		return error;

	/* Never lower voltage for a clock still above the requested OPP. */
	if (sc->sc_supply != NULL && target_uv < old_uv) {
		if (rate > new_rate)
			return EIO;
		error = fdtbus_regulator_set_voltage_triple(sc->sc_supply,
		    target_uv, min_uv, max_uv);
		if (error != 0)
			aprint_error_dev(sc->sc_dev,
			    "cannot lower voltage at %u Hz: %d\n", rate, error);
	}

	return 0;
}

/* Set an available point by its rate in MHz.  The caller holds sc_busy. */
static int
cpufreq_dt_set_mhz(struct cpufreq_dt_softc *sc, u_int mhz)
{
	ssize_t n;

	for (n = 0; n < sc->sc_nopp; n++)
		if (sc->sc_opp[n].freq_khz / 1000 == mhz)
			return cpufreq_dt_set_rate(sc, sc->sc_opp[n].freq_khz);
	return EINVAL;
}

/* True when the load governor asks for the idle rate. */
static bool
cpufreq_dt_idle(struct cpufreq_dt_softc *sc)
{

#ifdef CPU_GOVERNOR
	return sc->sc_freq_idle != 0 && cpugov_idle();
#else
	return false;
#endif
}

/*
 * Set the rate that the settings and the load governor ask for.  The caller
 * holds sc_busy.
 */
static int
cpufreq_dt_set_wanted(struct cpufreq_dt_softc *sc)
{
	const bool idle = cpufreq_dt_idle(sc);
	const u_int mhz = idle ?
	    MIN(sc->sc_freq_idle, sc->sc_freq_target) : sc->sc_freq_target;
	int error;

	/* A change that fails half way leaves the clock possibly low. */
	if (idle)
		sc->sc_freq_lowered = true;
	error = cpufreq_dt_set_mhz(sc, mhz);
	if (error == 0)
		sc->sc_freq_lowered = idle;
	return error;
}

static void
cpufreq_dt_lock(struct cpufreq_dt_softc *sc)
{

	while (atomic_cas_uint(&sc->sc_busy, 0, 1) != 0)
		kpause("cpufreq", false, 1, NULL);
}

#ifdef CPU_GOVERNOR
/*
 * The default rate without load: the fastest point that needs no more than
 * the lowest voltage, so a short task ends sooner there.  Without different
 * voltages, the slowest point.
 */
static u_int
cpufreq_dt_idle_mhz(struct cpufreq_dt_softc *sc)
{
	u_int min_uv = UINT_MAX, max_uv = 0, slow = UINT_MAX, fast = 0;
	ssize_t n;

	for (n = 0; n < sc->sc_nopp; n++) {
		min_uv = MIN(min_uv, sc->sc_opp[n].voltage_target_uv);
		max_uv = MAX(max_uv, sc->sc_opp[n].voltage_target_uv);
		slow = MIN(slow, sc->sc_opp[n].freq_khz);
	}
	if (min_uv == max_uv)
		return slow / 1000;
	for (n = 0; n < sc->sc_nopp; n++) {
		if (sc->sc_opp[n].voltage_target_uv == min_uv)
			fast = MAX(fast, sc->sc_opp[n].freq_khz);
	}
	return fast / 1000;
}

static int
cpufreq_dt_governor_apply(void *arg)
{
	struct cpufreq_dt_softc * const sc = arg;
	int error = 0;

	cpufreq_dt_lock(sc);
	/* A domain that the governor never lowered keeps its rate. */
	if (!sc->sc_freq_throttle &&
	    (cpufreq_dt_idle(sc) || sc->sc_freq_lowered))
		error = cpufreq_dt_set_wanted(sc);
	atomic_dec_uint(&sc->sc_busy);
	return error;
}
#endif

static void
cpufreq_dt_throttle_enable(device_t dev)
{
	struct cpufreq_dt_softc * const sc = device_private(dev);

	if (sc->sc_freq_throttle)
		return;

	const u_int freq_khz = sc->sc_opp[sc->sc_nopp - 1].freq_khz;

	cpufreq_dt_lock(sc);

	/* Remember the rate to restore before it is lowered. */
	if (sc->sc_freq_target == 0)
		sc->sc_freq_target = clk_get_rate(sc->sc_clk) / 1000000;

	if (cpufreq_dt_set_rate(sc, freq_khz) == 0) {
		aprint_debug_dev(sc->sc_dev, "throttle enabled (%u.%03u MHz)\n",
		    freq_khz / 1000, freq_khz % 1000);
		sc->sc_freq_throttle = true;
	}

	atomic_dec_uint(&sc->sc_busy);
}

static void
cpufreq_dt_throttle_disable(device_t dev)
{
	struct cpufreq_dt_softc * const sc = device_private(dev);

	if (!sc->sc_freq_throttle)
		return;

	cpufreq_dt_lock(sc);

	if (cpufreq_dt_set_wanted(sc) == 0) {
		aprint_debug_dev(sc->sc_dev, "throttle disabled\n");
		sc->sc_freq_throttle = false;
	}

	atomic_dec_uint(&sc->sc_busy);
}

static int
cpufreq_dt_sysctl_helper(SYSCTLFN_ARGS)
{
	struct cpufreq_dt_softc * const sc = rnode->sysctl_data;
	struct sysctlnode node;
	u_int fq, oldfq, *setting = NULL;
	int error, n;

	node = *rnode;
	node.sysctl_data = &fq;

	if (sc->sc_freq_target == 0)
		sc->sc_freq_target = clk_get_rate(sc->sc_clk) / 1000000;

	if (rnode->sysctl_num == sc->sc_node_target)
		setting = &sc->sc_freq_target;
#ifdef CPU_GOVERNOR
	else if (rnode->sysctl_num == sc->sc_node_idle)
		setting = &sc->sc_freq_idle;
#endif
	fq = setting != NULL ? *setting : clk_get_rate(sc->sc_clk) / 1000000;
	oldfq = fq;

	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL || setting == NULL)
		return error;

	/* Writing the running target again has nothing to do. */
	if (setting == &sc->sc_freq_target && fq == oldfq &&
	    fq == clk_get_rate(sc->sc_clk) / 1000000)
		return 0;

	/* The idle rate 0 turns the load governor off for this domain. */
	if (setting != &sc->sc_freq_idle || fq != 0) {
		for (n = 0; n < sc->sc_nopp; n++)
			if (sc->sc_opp[n].freq_khz / 1000 == fq)
				break;
		if (n == sc->sc_nopp)
			return EINVAL;
	}

	cpufreq_dt_lock(sc);

	oldfq = *setting;
	*setting = fq;
	/* A new idle rate alone does not move a domain that stays busy. */
	if (!sc->sc_freq_throttle && (setting == &sc->sc_freq_target ||
	    cpufreq_dt_idle(sc) || sc->sc_freq_lowered))
		error = cpufreq_dt_set_wanted(sc);
	if (error != 0)
		*setting = oldfq;

	atomic_dec_uint(&sc->sc_busy);

	return error;
}

static int
cpufreq_dt_sysctl_voltage(SYSCTLFN_ARGS)
{
	struct cpufreq_dt_softc * const sc = rnode->sysctl_data;
	struct sysctlnode node;
	u_int uv;
	int error, value;

	error = fdtbus_regulator_get_voltage(sc->sc_supply, &uv);
	if (error != 0)
		return error;
	value = uv;
	node = *rnode;
	node.sysctl_data = &value;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static struct cpu_info *
cpufreq_dt_cpu_lookup(cpuid_t mpidr)
{
	CPU_INFO_ITERATOR cii;
	struct cpu_info *ci;

	for (CPU_INFO_FOREACH(cii, ci)) {
		if (ci->ci_cpuid == mpidr)
			return ci;
	}

	return NULL;
}

/*
 * The fastest point that is not above the rate, or the slowest point.  The
 * points are sorted, fastest first.
 */
static u_int
cpufreq_dt_point_mhz(struct cpufreq_dt_softc *sc, u_int khz)
{
	ssize_t n;

	for (n = 0; n < sc->sc_nopp - 1; n++)
		if (sc->sc_opp[n].freq_khz <= khz)
			break;
	return sc->sc_opp[n].freq_khz / 1000;
}

/*
 * "MHz:milliseconds" of each point, slowest first.  A reader can compare two
 * values; its own load changes the rate only for a short time.
 */
static int
cpufreq_dt_sysctl_residency(SYSCTLFN_ARGS)
{
	struct cpufreq_dt_softc * const sc = rnode->sysctl_data;
	const size_t size = sc->sc_nopp * sizeof("4294967:18446744073709551 ");
	struct sysctlnode node;
	char *buf;
	size_t len = 0;
	ssize_t n;
	int error;

	buf = kmem_zalloc(size, KM_SLEEP);
	cpufreq_dt_lock(sc);
	cpufreq_dt_count_time(sc, sc->sc_time_khz);
	for (n = sc->sc_nopp - 1; n >= 0; n--)
		len += snprintf(buf + len, size - len, "%s%u:%" PRIu64,
		    len != 0 ? " " : "", sc->sc_opp[n].freq_khz / 1000,
		    sc->sc_opp[n].time_us / 1000);
	atomic_dec_uint(&sc->sc_busy);

	node = *rnode;
	node.sysctl_data = buf;
	node.sysctl_size = size;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	kmem_free(buf, size);
	return error;
}

static void
cpufreq_dt_init_sysctl(struct cpufreq_dt_softc *sc)
{
	const struct sysctlnode *node, *cpunode;
	struct sysctllog *cpufreq_log = NULL;
	struct cpu_info *ci;
	bus_addr_t mpidr;
	int error, i;

	if (fdtbus_get_reg(sc->sc_phandle, 0, &mpidr, 0) != 0)
		return;

	ci = cpufreq_dt_cpu_lookup(mpidr);
	if (ci == NULL)
		return;

	/* A shared OPP table describes one frequency domain. */
	sc->sc_cpus = kmem_alloc(sizeof(*sc->sc_cpus) * ncpu, KM_SLEEP);
	sc->sc_cpus[sc->sc_ncpu++] = cpu_index(ci);
	if (sc->sc_table.phandle > 0) {
		for (int child = OF_child(OF_parent(sc->sc_phandle)); child;
		    child = OF_peer(child)) {
			if (child == sc->sc_phandle ||
			    fdtbus_get_phandle(child, "operating-points-v2") !=
			    sc->sc_table.phandle ||
			    fdtbus_get_reg(child, 0, &mpidr, NULL) != 0)
				continue;
			struct cpu_info *member = cpufreq_dt_cpu_lookup(mpidr);
			if (member != NULL && sc->sc_ncpu < ncpu)
				sc->sc_cpus[sc->sc_ncpu++] = cpu_index(member);
		}
	}

	sc->sc_freq_available = kmem_zalloc(strlen("XXXX ") * sc->sc_nopp, KM_SLEEP);
	for (i = 0; i < sc->sc_nopp; i++) {
		char buf[6];
		snprintf(buf, sizeof(buf), i ? " %u" : "%u", sc->sc_opp[i].freq_khz / 1000);
		strcat(sc->sc_freq_available, buf);
	}

	error = sysctl_createv(&cpufreq_log, 0, NULL, &node,
	    CTLFLAG_PERMANENT, CTLTYPE_NODE, "machdep", NULL,
	    NULL, 0, NULL, 0, CTL_MACHDEP, CTL_EOL);
	if (error)
		goto sysctl_failed;
	error = sysctl_createv(&cpufreq_log, 0, &node, &node,
	    0, CTLTYPE_NODE, "cpufreq", NULL,
	    NULL, 0, NULL, 0, CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;
	error = sysctl_createv(&cpufreq_log, 0, &node, &cpunode,
	    0, CTLTYPE_NODE, cpu_name(ci), NULL,
	    NULL, 0, NULL, 0, CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;

	error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "target", NULL,
	    cpufreq_dt_sysctl_helper, 0, (void *)sc, 0,
	    CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;
	sc->sc_node_target = node->sysctl_num;

	error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "current", NULL,
	    cpufreq_dt_sysctl_helper, 0, (void *)sc, 0,
	    CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;
	sc->sc_node_current = node->sysctl_num;

	error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
	    0, CTLTYPE_STRING, "available", NULL,
	    NULL, 0, sc->sc_freq_available, 0,
	    CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;
	sc->sc_node_available = node->sysctl_num;

	if (sc->sc_supply != NULL) {
		error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
		    0, CTLTYPE_INT, "voltage",
		    SYSCTL_DESCR("CPU supply voltage, uV"),
		    cpufreq_dt_sysctl_voltage, 0, (void *)sc, 0,
		    CTL_CREATE, CTL_EOL);
		if (error)
			goto sysctl_failed;
	}

	error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
	    0, CTLTYPE_STRING, "residency",
	    SYSCTL_DESCR("Time at each rate since attach, MHz:ms"),
	    cpufreq_dt_sysctl_residency, 0, (void *)sc, 0,
	    CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;

#ifdef CPU_GOVERNOR
	error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
	    CTLFLAG_READWRITE, CTLTYPE_INT, "idle",
	    SYSCTL_DESCR("MHz without load (kern.cpugov), 0: target"),
	    cpufreq_dt_sysctl_helper, 0, (void *)sc, 0,
	    CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;
	sc->sc_node_idle = node->sysctl_num;
#endif

	error = sysctl_createv(&cpufreq_log, 0, &cpunode, &node,
	    0, CTLTYPE_STRUCT, "cpus", SYSCTL_DESCR("CPU indices in this domain"),
	    NULL, 0, sc->sc_cpus, sc->sc_ncpu * sizeof(*sc->sc_cpus),
	    CTL_CREATE, CTL_EOL);
	if (error)
		goto sysctl_failed;

	return;

sysctl_failed:
	aprint_error_dev(sc->sc_dev, "couldn't create sysctl nodes: %d\n", error);
	sysctl_teardown(&cpufreq_log);
}

static int
cpufreq_dt_parse_opp(struct cpufreq_dt_softc *sc)
{
	const int phandle = sc->sc_phandle;
	const u_int *opp;
	int len, i;

	opp = fdtbus_get_prop(phandle, "operating-points", &len);
	if (len < 8)
		return ENXIO;

	sc->sc_nopp = len / 8;
	sc->sc_opp = kmem_zalloc(sizeof(*sc->sc_opp) * sc->sc_nopp, KM_SLEEP);
	for (i = 0; i < sc->sc_nopp; i++, opp += 2) {
		sc->sc_opp[i].freq_khz = be32toh(opp[0]);
		u_int voltage_uv =  be32toh(opp[1]);
		sc->sc_opp[i].voltage_target_uv = voltage_uv;
		sc->sc_opp[i].voltage_min_uv = voltage_uv;
		sc->sc_opp[i].voltage_max_uv = voltage_uv;
	}

	return 0;
}

static const struct fdt_opp_info *
cpufreq_dt_lookup_opp_info(const int opp_table)
{
	__link_set_decl(fdt_opps, struct fdt_opp_info);
	struct fdt_opp_info * const *opp;
	const struct fdt_opp_info *best_opp = NULL;
	int match, best_match = 0;

	__link_set_foreach(opp, fdt_opps) {
		const struct device_compatible_entry compat_data[] = {
			{ .compat = (*opp)->opp_compat },
			DEVICE_COMPAT_EOL
		};

		match = of_compatible_match(opp_table, compat_data);
		if (match > best_match) {
			best_match = match;
			best_opp = *opp;
		}
	}

	return best_opp;
}

static bool
cpufreq_dt_opp_v2_supported(const int opp_table, const int opp_node)
{
	return true;
}

FDT_OPP(opp_v2, "operating-points-v2", cpufreq_dt_opp_v2_supported);

static bool
cpufreq_dt_node_supported(const struct fdt_opp_info *opp_info, const int opp_table, const int opp_node)
{
	if (!fdtbus_status_okay(opp_node))
		return false;
	if (of_hasprop(opp_node, "opp-suspend"))
		return false;

	if (opp_info != NULL)
		return opp_info->opp_supported(opp_table, opp_node);

	return false;
}

static int
cpufreq_dt_parse_opp_v2(struct cpufreq_dt_softc *sc)
{
	const int phandle = sc->sc_phandle;
	struct cpufreq_dt_table *table;
	const struct fdt_opp_info *opp_info;
	const u_int *opp_uv;
	uint64_t opp_hz;
	int opp_node, len, index;

	const int opp_table = fdtbus_get_phandle(phandle, "operating-points-v2");
	if (opp_table < 0)
		return ENOENT;

	/* If the table is shared, only setup a single instance */
	if (of_hasprop(opp_table, "opp-shared")) {
		TAILQ_FOREACH(table, &cpufreq_dt_tables, next)
			if (table->phandle == opp_table)
				return EEXIST;
		sc->sc_table.phandle = opp_table;
		TAILQ_INSERT_TAIL(&cpufreq_dt_tables, &sc->sc_table, next);
	}

	opp_info = cpufreq_dt_lookup_opp_info(opp_table);
	const char *uv_prop = "opp-microvolt";

	for (opp_node = OF_child(opp_table); opp_node; opp_node = OF_peer(opp_node)) {
		if (!cpufreq_dt_node_supported(opp_info, opp_table, opp_node))
			continue;
		sc->sc_nopp++;
	}

	if (sc->sc_nopp == 0)
		return EINVAL;

	if (opp_info != NULL && opp_info->opp_microvolt != NULL)
		uv_prop = opp_info->opp_microvolt(opp_table);
	if (opp_info != NULL)
		sc->sc_keep_boot_rate = opp_info->opp_keep_boot_rate;

	sc->sc_opp = kmem_zalloc(sizeof(*sc->sc_opp) * sc->sc_nopp, KM_SLEEP);
	index = sc->sc_nopp - 1;
	/* Origin: EmberBSD (AI-assisted), remove the unused OPP counter. */
	for (opp_node = OF_child(opp_table); opp_node; opp_node = OF_peer(opp_node)) {
		if (!cpufreq_dt_node_supported(opp_info, opp_table, opp_node))
			continue;

		if (of_getprop_uint64(opp_node, "opp-hz", &opp_hz) != 0)
			return EINVAL;
		sc->sc_opp[index].freq_khz = (u_int)(opp_hz / 1000);

		opp_uv = fdtbus_get_prop(opp_node, uv_prop, &len);
		if (opp_uv == NULL)
			return EINVAL;
		if (len == 3 * sizeof(uint32_t)) {
			sc->sc_opp[index].voltage_target_uv = be32toh(opp_uv[0]);
			sc->sc_opp[index].voltage_min_uv = be32toh(opp_uv[1]);
			sc->sc_opp[index].voltage_max_uv = be32toh(opp_uv[2]);
		} else if (len == sizeof(uint32_t)) {
			u_int voltage_uv = be32toh(opp_uv[0]);
			sc->sc_opp[index].voltage_target_uv = voltage_uv;
			sc->sc_opp[index].voltage_min_uv = voltage_uv;
			sc->sc_opp[index].voltage_max_uv = voltage_uv;
		} else {
			return EINVAL;
		}

		of_getprop_uint32(opp_node, "clock-latency-ns", &sc->sc_opp[index].latency_ns);
		--index;
	}

	return 0;
}

static int
cpufreq_dt_parse(struct cpufreq_dt_softc *sc)
{
	const int phandle = sc->sc_phandle;
	int error, i;

	if (of_hasprop(phandle, "cpu-supply")) {
		sc->sc_supply = fdtbus_regulator_acquire(phandle, "cpu-supply");
		if (sc->sc_supply == NULL) {
			aprint_error_dev(sc->sc_dev,
			    "couldn't acquire cpu-supply\n");
			return ENXIO;
		}
	}
	sc->sc_clk = fdtbus_clock_get_index(phandle, 0);
	if (sc->sc_clk == NULL) {
		aprint_error_dev(sc->sc_dev, "couldn't acquire clock\n");
		return ENXIO;
	}

	mutex_enter(&cpufreq_dt_tables_lock);
	if (of_hasprop(phandle, "operating-points"))
		error = cpufreq_dt_parse_opp(sc);
	else if (of_hasprop(phandle, "operating-points-v2"))
		error = cpufreq_dt_parse_opp_v2(sc);
	else
		error = EINVAL;
	mutex_exit(&cpufreq_dt_tables_lock);

	if (error) {
		if (error != EEXIST)
			aprint_error_dev(sc->sc_dev,
			    "couldn't parse operating points: %d\n", error);
		return error;
	}

	for (i = 0; i < sc->sc_nopp; i++) {
		aprint_debug_dev(sc->sc_dev, "supported rate: %u.%03u MHz, %u uV\n",
		    sc->sc_opp[i].freq_khz / 1000,
		    sc->sc_opp[i].freq_khz % 1000,
		    sc->sc_opp[i].voltage_target_uv);
	}

	return 0;
}

static int
cpufreq_dt_match(device_t parent, cfdata_t cf, void *aux)
{
	struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	bus_addr_t addr;

	if (fdtbus_get_reg(phandle, 0, &addr, NULL) != 0)
		return 0;

	if (!of_hasprop(phandle, "clocks"))
		return 0;

	if (!of_hasprop(phandle, "operating-points") &&
	    !of_hasprop(phandle, "operating-points-v2"))
		return 0;

	return 1;
}

static void
cpufreq_dt_init(device_t self)
{
	struct cpufreq_dt_softc * const sc = device_private(self);
	int error;

	if ((error = cpufreq_dt_parse(sc)) != 0)
		return;

	/*
	 * The first rate change must not overlap a throttle request or a
	 * sysctl write: both would interleave the voltage and clock steps.
	 */
	sc->sc_busy = 1;

	cpufreq_dt_count_time(sc, clk_get_rate(sc->sc_clk) / 1000);

	pmf_event_register(sc->sc_dev, PMFE_THROTTLE_ENABLE, cpufreq_dt_throttle_enable, true);
	pmf_event_register(sc->sc_dev, PMFE_THROTTLE_DISABLE, cpufreq_dt_throttle_disable, true);

	cpufreq_dt_init_sysctl(sc);

	if (sc->sc_nopp > 0 && sc->sc_keep_boot_rate) {
		const u_int boot_khz = clk_get_rate(sc->sc_clk) / 1000;

		/* Throttling restores this point. */
		sc->sc_freq_target = cpufreq_dt_point_mhz(sc, boot_khz);
		aprint_normal_dev(sc->sc_dev,
		    "boot rate kept: %u MHz, points up to %u MHz\n",
		    boot_khz / 1000, sc->sc_opp[0].freq_khz / 1000);
	} else if (sc->sc_nopp > 0) {
		struct cpufreq_dt_opp * const opp = &sc->sc_opp[0];

		aprint_normal_dev(sc->sc_dev, "rate: %u.%03u MHz, %u uV\n",
		    opp->freq_khz / 1000, opp->freq_khz % 1000,
		    opp->voltage_target_uv);
		/*
		 * Keep the target on a point: the clock can report a rate
		 * that is rounded down.
		 */
		if (cpufreq_dt_set_rate(sc, opp->freq_khz) == 0)
			sc->sc_freq_target = opp->freq_khz / 1000;
		else
			sc->sc_freq_target = cpufreq_dt_point_mhz(sc,
			    clk_get_rate(sc->sc_clk) / 1000);
	}
#ifdef CPU_GOVERNOR
	if (sc->sc_nopp > 0) {
		sc->sc_freq_idle = cpufreq_dt_idle_mhz(sc);
#ifdef CPU_GOVERNOR_DEFAULT_ON
		/*
		 * The configuration accepts every point: load uses the
		 * fastest one, and the governor owns the rate from here.
		 */
		if (sc->sc_keep_boot_rate)
			sc->sc_freq_target = sc->sc_opp[0].freq_khz / 1000;
		sc->sc_freq_lowered = true;
		aprint_normal_dev(sc->sc_dev,
		    "load governor on: %u MHz idle, %u MHz under load\n",
		    sc->sc_freq_idle, sc->sc_freq_target);
#endif
		cpugov_register(cpufreq_dt_governor_apply, sc);
	}
#endif
	atomic_dec_uint(&sc->sc_busy);
}

static int
cpufreq_dt_lock_init(void)
{
	mutex_init(&cpufreq_dt_tables_lock, MUTEX_DEFAULT, IPL_NONE);
	return 0;
}

static void
cpufreq_dt_attach(device_t parent, device_t self, void *aux)
{
	static ONCE_DECL(locks);
	struct cpufreq_dt_softc * const sc = device_private(self);
	struct fdt_attach_args * const faa = aux;

	RUN_ONCE(&locks, cpufreq_dt_lock_init);

	sc->sc_dev = self;
	sc->sc_phandle = faa->faa_phandle;

	aprint_naive("\n");
	aprint_normal("\n");

	config_interrupts(self, cpufreq_dt_init);
}

CFATTACH_DECL_NEW(cpufreq_dt, sizeof(struct cpufreq_dt_softc),
    cpufreq_dt_match, cpufreq_dt_attach, NULL, NULL);
