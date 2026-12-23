/* Origin: EmberBSD; secondary processors must run before the boot goes on. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* Some hosts define these NetBSD macros in their own headers. */
#undef __BIT
#undef __arraycount
#undef __asm
#undef __volatile
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef struct { unsigned long bits; } kcpuset_t;
#define __BIT(n) (1UL << (n))
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#define __asm
#define __volatile(...) secondaries_step()
#define CPUINDEX_DIVISOR (sizeof(unsigned long) * 8)
#define RB_MD1 1
#define VPRINTF(...) ((void)0)
#define dmb(x) ((void)0)
#define dsb(x) ((void)0)
#define sev() ((void)0)
#define atomic_or_ulong(p, v) (*(p) |= (v))
#define atomic_load_acquire(p) (*(p))
#define SPINLOCK_BACKOFF_HOOK secondaries_step()

#define NCPU 4
static const int boothowto, ncpu = NCPU;
static unsigned long arm_cpu_mbox[1], arm_cpu_hatched[1];
static kcpuset_t attached = { 1 }, running = { 1 };
static kcpuset_t *kcpuset_attached = &attached, *kcpuset_running = &running;
static u_int steps;

/*
 * A secondary processor clears its mailbox bit at the end of cpu_hatch() and
 * reaches idle_loop() some time later.
 */
static void
secondaries_step(void)
{

	steps++;
	for (u_int n = 1; n < NCPU; n++) {
		if (steps >= n)
			arm_cpu_mbox[0] &= ~__BIT(n);
		if (steps >= n + 100)
			running.bits |= __BIT(n);
	}
	assert(steps < 1000);
}

static void
kcpuset_set(kcpuset_t *set, u_int cpu)
{

	set->bits |= __BIT(cpu);
}

static bool
kcpuset_isset(const kcpuset_t *set, u_int cpu)
{

	return (set->bits & __BIT(cpu)) != 0;
}

static bool
cpu_hatched_p(u_int cpu)
{

	return (arm_cpu_hatched[0] & __BIT(cpu)) != 0;
}

#include "cpu-boot.h"

int
main(void)
{

	/* CPU 2 did not answer; the others are waiting in the mailbox. */
	arm_cpu_hatched[0] = __BIT(1) | __BIT(3);
	cpu_boot_secondary_processors();

	assert(attached.bits == (__BIT(0) | __BIT(1) | __BIT(3)));
	/* Both can take an IPI before the boot goes on. */
	assert(kcpuset_isset(kcpuset_running, 1));
	assert(kcpuset_isset(kcpuset_running, 3));
	puts("Arm secondary processor boot contract: PASS");
	return 0;
}
