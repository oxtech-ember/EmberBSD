/* SPDX-License-Identifier: BSD-2-Clause */
/* Origin: EmberBSD (AI-assisted). */

#include <sys/types.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define MULTIPROCESSOR
#define SPCF_RUNNING		1
#define CPU_INFO_ITERATOR	unsigned int
#define CPU_INFO_FOREACH(i, ci) \
	(i) = 0; (i) < 4 && ((ci) = &cpus[i]) != NULL; (i)++
#define curcpu()		(&cpus[1])
#define cpu_name(ci)		"test CPU"
#define ipi_percpu_ready()	ready
#define kpreempt_disabled()	pinned

static struct cpu_info {
	unsigned int ci_cpuid;
	struct { int spc_flags; } ci_schedstate;
} cpus[] = {
	{ 0, { SPCF_RUNNING } }, { 1, { SPCF_RUNNING } },
	{ 2, { 0 } }, { 3, { SPCF_RUNNING } }
};
static unsigned int ncpuonline = 3;
static void (*handler)(void *);
static unsigned int sent, stops, checks, delays, poweroffs;
static bool ready, pinned, refuse;

static unsigned int
ipi_register(void (*fn)(void *), void *arg)
{

	assert(handler == NULL && arg == NULL);
	handler = fn;
	return 1;
}

static int
psci_cpu_off(void)
{

	stops++;
	return 0;
}

static void
ipi_trigger(unsigned int id, struct cpu_info *ci)
{
	const unsigned int bit = 1U << ci->ci_cpuid;

	assert(id == 1 && (sent & bit) == 0);
	sent |= bit;
	handler(NULL);
}

static void
delay(unsigned int us)
{

	assert(us > 0 && ++delays <= 100000);
}

static void
psci_system_off(void)
{

	poweroffs++;
}

static int psci_affinity_info(uint64_t, uint32_t);

#include "psci-poweroff.inc"

static int
psci_affinity_info(uint64_t cpu, uint32_t level)
{

	/* Send both IPIs before the first poll. CPU 1 is local. CPU 2 is down. */
	assert(sent == 0x9 && stops == 2 && level == 0);
	assert(cpu == 0 || cpu == 3);
	assert(++checks <= 100000);
	if (refuse)
		return cpu == 0 ? PSCI_AFFINITY_INFO_ON : -1;
	return checks == 1 ? PSCI_AFFINITY_INFO_ON_PENDING :
	    PSCI_AFFINITY_INFO_OFF;
}

int
main(void)
{

	psci_poweroff_init();
	psci_poweroff_init();
	assert(handler != NULL);

	psci_poweroff();
	assert(poweroffs == 1 && sent == 0 && checks == 0);
	ready = true;
	psci_poweroff();
	assert(poweroffs == 2 && sent == 0 && checks == 0);
	pinned = true;
	ncpuonline = 1;
	psci_poweroff();
	assert(poweroffs == 3 && sent == 0 && checks == 0);

	ncpuonline = 3;
	psci_poweroff();
	assert(poweroffs == 4 && checks == 3 && delays == 1);

	/* Firmware can leave a CPU on or reject the state query. */
	sent = stops = checks = delays = 0;
	refuse = true;
	psci_poweroff();
	assert(poweroffs == 5 && delays > 0 && checks == delays + 1);
	return 0;
}
