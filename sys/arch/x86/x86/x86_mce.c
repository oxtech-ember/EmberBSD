/*	$NetBSD$	*/

/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2009 Hudson River Trading LLC
 * Written by: John H. Baldwin <jhb@FreeBSD.org>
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/*
 * x86 machine check setup.
 *
 * The bank initialisation follows FreeBSD sys/x86/x86/mca.c.  It is adapted
 * for EmberBSD: every CPU sets CR4.MCE, prints the errors that the banks
 * kept over a reset, and prints them again before the panic of a machine
 * check.  Without CR4.MCE a machine check shuts the processor down, and the
 * platform resets without a message.
 *
 * A CPU with machine check exceptions but without the bank architecture
 * (Pentium) keeps CR4.MCE off: its error signal is often not wired.
 * Corrected errors are not collected: there is no CMCI handler or poll.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/cpu.h>
#include <sys/device.h>

#include <machine/cpufunc.h>
#include <machine/specialreg.h>

#include <x86/cputypes.h>
#include <x86/cpuvar.h>
#include <x86/machdep.h>

/*
 * The banks use four MSRs each from 0x400.  Bank 32 would start at 0x480,
 * which is IA32_VMX_BASIC.
 */
#define	MCE_MAXBANKS		32

#define	MCE_CAP_COUNT		__BITS(7, 0)
#define	MCE_CAP_CTL_P		__BIT(8)
#define	MCE_STATUS_VAL		__BIT(63)
#define	MCE_STATUS_MISCV	__BIT(59)
#define	MCE_STATUS_ADDRV	__BIT(58)

#define	MCE_MSR_CTL(bank)	(MSR_MC0_CTL + 4 * (bank))
#define	MCE_MSR_STATUS(bank)	(MSR_MC0_STATUS + 4 * (bank))
#define	MCE_MSR_ADDR(bank)	(MSR_MC0_ADDR + 4 * (bank))
#define	MCE_MSR_MISC(bank)	(MSR_MC0_MISC + 4 * (bank))

static u_int
mce_banks(uint64_t cap)
{

	return MIN(__SHIFTOUT(cap, MCE_CAP_COUNT), MCE_MAXBANKS);
}

/* Print the valid banks of the current CPU. */
static void
mce_print_banks(u_int banks)
{
	uint64_t status, addr, misc;
	u_int i;

	for (i = 0; i < banks; i++) {
		status = rdmsr(MCE_MSR_STATUS(i));
		if ((status & MCE_STATUS_VAL) == 0)
			continue;
		addr = (status & MCE_STATUS_ADDRV) ? rdmsr(MCE_MSR_ADDR(i)) : 0;
		misc = (status & MCE_STATUS_MISCV) ? rdmsr(MCE_MSR_MISC(i)) : 0;
		printf("cpu%u: machine check bank %u: status %#" PRIx64 " addr %#" PRIx64
		    " misc %#" PRIx64 "\n", cpu_index(curcpu()), i, status,
		    addr, misc);
	}
}

/* Set up machine checks on the current CPU. */
void
x86_mce_init(struct cpu_info *ci)
{
	uint64_t cap, ctl;
	u_int banks, family, model, i;

	KASSERT(ci == curcpu());

	if ((cpu_feature[0] & CPUID_MCE) == 0 ||
	    (cpu_feature[0] & CPUID_MCA) == 0)
		return;

	cap = rdmsr(MSR_MCG_CAP);
	banks = mce_banks(cap);
	if (CPU_IS_PRIMARY(ci)) {
		aprint_verbose("cpu0: machine check capability %#" PRIx64 "\n",
		    cap);
		if (__SHIFTOUT(cap, MCE_CAP_COUNT) > MCE_MAXBANKS)
			aprint_normal("cpu0: machine check reports %u banks, "
			    "%u are used\n",
			    (u_int)__SHIFTOUT(cap, MCE_CAP_COUNT),
			    banks);
	}
	if (cap & MCE_CAP_CTL_P)
		wrmsr(MSR_MCG_CTL, ~0ULL);

	/* The banks keep their errors over a warm reset. */
	mce_print_banks(banks);

	family = CPUID_TO_FAMILY(cpu_info_primary.ci_signature);
	model = CPUID_TO_MODEL(cpu_info_primary.ci_signature);
	for (i = 0; i < banks; i++) {
		ctl = ~0ULL;
		/* AMD family 0Fh to 16h: no GART table walk errors. */
		if (cpu_vendor == CPUVENDOR_AMD && i == 4 &&
		    family >= 0xf && family < 0x17)
			ctl &= ~__BIT(10);
		/*
		 * Leave MC0_CTL of the firmware on Intel family 6 before
		 * Nehalem, where it is reserved, and on the AMD K7, where
		 * bank 0 reports false errors on some parts.
		 */
		if (!(i == 0 && family == 6 &&
		    (cpu_vendor == CPUVENDOR_AMD ||
		    (cpu_vendor == CPUVENDOR_INTEL && model < 0x1a))))
			wrmsr(MCE_MSR_CTL(i), ctl);
		wrmsr(MCE_MSR_STATUS(i), 0);
	}

	lcr4(rcr4() | CR4_MCE);
}

/* Called for a machine check before the panic. */
void
x86_mce_report(void)
{
	uint64_t cap;

	if ((cpu_feature[0] & CPUID_MCA) == 0)
		return;
	/* The banks belong to this CPU.  The trap runs with interrupts on. */
	kpreempt_disable();
	cap = rdmsr(MSR_MCG_CAP);
	printf("cpu%u: machine check, MCG_STATUS %#" PRIx64 "\n",
	    cpu_index(curcpu()), rdmsr(MSR_MCG_STATUS));
	mce_print_banks(mce_banks(cap));
	kpreempt_enable();
}
