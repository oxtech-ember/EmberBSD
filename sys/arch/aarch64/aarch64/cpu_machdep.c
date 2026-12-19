/* $NetBSD: cpu_machdep.c,v 1.16 2024/12/30 19:13:48 jmcneill Exp $ */

/*-
 * Copyright (c) 2014, 2019 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Matt Thomas of 3am Software Foundry.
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
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/cdefs.h>

__KERNEL_RCSID(1, "$NetBSD: cpu_machdep.c,v 1.16 2024/12/30 19:13:48 jmcneill Exp $");

#include "opt_multiprocessor.h"
#include "opt_ddb.h"
#include "opt_fdt.h"
#ifdef FDT
#include "psci_fdt.h"
#endif

#define _INTR_PRIVATE

#include <sys/param.h>
#include <sys/types.h>
#include <sys/atomic.h>
#include <sys/clockintr.h>
#include <sys/cpu.h>
#include <sys/kernel.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include <sys/intr.h>
#include <sys/kmem.h>
#include <sys/xcall.h>

#include <uvm/uvm_extern.h>

#include <arm/arm/psci.h>
#include <aarch64/armreg.h>
#include <aarch64/db_machdep.h>
#include <aarch64/frame.h>
#include <aarch64/locore.h>
#include <aarch64/machdep.h>
#include <aarch64/pcb.h>
#include <aarch64/userret.h>
#include <aarch64/cpufunc.h>

void (*arm_cpu_idle)(void) = aarch64_cpu_idle_wfi;
void (*aarch64_intr_resume)(struct cpu_info *);

#ifdef __HAVE_FAST_SOFTINTS
#if IPL_VM != IPL_SOFTSERIAL + 1
#error IPLs are screwed up
#elif IPL_SOFTSERIAL != IPL_SOFTNET + 1
#error IPLs are screwed up
#elif IPL_SOFTNET != IPL_SOFTBIO + 1
#error IPLs are screwed up
#elif IPL_SOFTBIO != IPL_SOFTCLOCK + 1
#error IPLs are screwed up
#elif !(IPL_SOFTCLOCK > IPL_NONE)
#error IPLs are screwed up
#elif (IPL_NONE != 0)
#error IPLs are screwed up
#endif

#ifndef __HAVE_PIC_FAST_SOFTINTS
#define SOFTINT2IPLMAP \
	(((IPL_SOFTSERIAL - IPL_SOFTCLOCK) << (SOFTINT_SERIAL * 4)) | \
	 ((IPL_SOFTNET    - IPL_SOFTCLOCK) << (SOFTINT_NET    * 4)) | \
	 ((IPL_SOFTBIO    - IPL_SOFTCLOCK) << (SOFTINT_BIO    * 4)) | \
	 ((IPL_SOFTCLOCK  - IPL_SOFTCLOCK) << (SOFTINT_CLOCK  * 4)))
#define SOFTINT2IPL(l)	((SOFTINT2IPLMAP >> ((l) * 4)) & 0x0f)

/*
 * This returns a mask of softint IPLs that be dispatch at <ipl>
 */
#define SOFTIPLMASK(ipl) ((0x0f << (ipl)) & 0x0f)
CTASSERT(SOFTIPLMASK(IPL_NONE)		== 0x0000000f);
CTASSERT(SOFTIPLMASK(IPL_SOFTCLOCK)	== 0x0000000e);
CTASSERT(SOFTIPLMASK(IPL_SOFTBIO)	== 0x0000000c);
CTASSERT(SOFTIPLMASK(IPL_SOFTNET)	== 0x00000008);
CTASSERT(SOFTIPLMASK(IPL_SOFTSERIAL)	== 0x00000000);

void
softint_trigger(uintptr_t mask)
{
	curcpu()->ci_softints |= mask;
}

void
softint_init_md(lwp_t *l, u_int level, uintptr_t *machdep)
{
	lwp_t ** lp = &l->l_cpu->ci_softlwps[level];
	KASSERT(*lp == NULL || *lp == l);
	*lp = l;
	*machdep = 1 << SOFTINT2IPL(level);
	KASSERT(level != SOFTINT_CLOCK ||
	    *machdep == (1 << (IPL_SOFTCLOCK  - IPL_SOFTCLOCK)));
	KASSERT(level != SOFTINT_BIO ||
	    *machdep == (1 << (IPL_SOFTBIO    - IPL_SOFTCLOCK)));
	KASSERT(level != SOFTINT_NET ||
	    *machdep == (1 << (IPL_SOFTNET    - IPL_SOFTCLOCK)));
	KASSERT(level != SOFTINT_SERIAL ||
	    *machdep == (1 << (IPL_SOFTSERIAL - IPL_SOFTCLOCK)));
}

void
dosoftints(void)
{
	struct cpu_info * const ci = curcpu();
	const int opl = ci->ci_cpl;
	const uint32_t softiplmask = SOFTIPLMASK(opl);
	int s;

	KDASSERT(kpreempt_disabled());

	s = splhigh();
	KASSERT(s == opl);
	for (;;) {
		u_int softints = ci->ci_softints & softiplmask;
		KASSERT((softints != 0) == ((ci->ci_softints >> opl) != 0));
		KASSERT(opl == IPL_NONE ||
		    (softints & (1 << (opl - IPL_SOFTCLOCK))) == 0);
		if (softints == 0) {
#ifdef __HAVE_PREEMPTION
			if (ci->ci_want_resched & RESCHED_KPREEMPT) {
				atomic_and_uint(&ci->ci_want_resched,
				    ~RESCHED_KPREEMPT);
				splsched();
				kpreempt(-2);
			}
#endif
			break;
		}
#define DOSOFTINT(n) \
		if (ci->ci_softints & (1 << (IPL_SOFT ## n - IPL_SOFTCLOCK))) {\
			ci->ci_softints &= \
			    ~(1 << (IPL_SOFT ## n - IPL_SOFTCLOCK)); \
			cpu_switchto_softint(ci->ci_softlwps[SOFTINT_ ## n], \
			    IPL_SOFT ## n); \
			continue; \
		}
		DOSOFTINT(SERIAL);
		DOSOFTINT(NET);
		DOSOFTINT(BIO);
		DOSOFTINT(CLOCK);
		panic("dosoftints wtf (softints=%u?, ipl=%d)", softints, opl);
	}
	splx(s);
}
#endif /* !__HAVE_PIC_FAST_SOFTINTS */
#endif /* __HAVE_FAST_SOFTINTS */

int
cpu_mcontext_validate(struct lwp *l, const mcontext_t *mcp)
{
	/*
	 * We intentionally don't verify that _REG_SP is aligned to
	 * 16-bytes boundaries because it can be legally misaligned as long
	 * as it's not used for accessing memory.
	 */
	if ((mcp->__gregs[_REG_SPSR] & ~SPSR_NZCV)
	    || (mcp->__gregs[_REG_PC] & 3))
		return EINVAL;

	return 0;
}

/*
 * Since the ucontext_t will be on the stack most of the time, make sure
 * it will keep the stack aligned.
 */
CTASSERT(sizeof(ucontext_t) % 16 == 0);

CTASSERT(sizeof(struct reg) == sizeof(__gregset_t));
CTASSERT(offsetof(struct reg, r_pc) == _REG_PC * sizeof(__greg_t));
CTASSERT(offsetof(struct reg, r_sp) == _REG_SP * sizeof(__greg_t));
CTASSERT(offsetof(struct reg, r_spsr) == _REG_SPSR * sizeof(__greg_t));
CTASSERT(offsetof(struct reg, r_tpidr) == _REG_TPIDR * sizeof(__greg_t));

CTASSERT(sizeof(struct fpreg) == sizeof(__fregset_t));
CTASSERT(offsetof(struct fpreg, fpcr) == offsetof(__fregset_t, __fpcr));
CTASSERT(offsetof(struct fpreg, fpsr) == offsetof(__fregset_t, __fpsr));

void
cpu_getmcontext(struct lwp *l, mcontext_t *mcp, unsigned int *flagsp)
{
	const struct trapframe * const tf = lwp_trapframe(l);

	memcpy(mcp->__gregs, &tf->tf_regs, sizeof(mcp->__gregs));
	mcp->__gregs[_REG_TPIDR] = (uintptr_t)l->l_private;
	mcp->__gregs[_REG_SPSR] &= ~SPSR_A64_BTYPE;

	if (fpu_used_p(l)) {
		const struct pcb * const pcb = lwp_getpcb(l);
		fpu_save(l);
		*flagsp |= _UC_FPU;
		mcp->__fregs = *(const __fregset_t *) &pcb->pcb_fpregs;
	}
	*flagsp |= _UC_CPU|_UC_TLSBASE;
}

int
cpu_setmcontext(struct lwp *l, const mcontext_t *mcp, unsigned int flags)
{
	struct proc * const p = l->l_proc;

	if (flags & _UC_CPU) {
		struct trapframe * const tf = lwp_trapframe(l);
		int error = cpu_mcontext_validate(l, mcp);
		if (error)
			return error;

		memcpy(&tf->tf_regs, mcp->__gregs, sizeof(tf->tf_regs));
	}

	if (flags & _UC_TLSBASE)
		l->l_private = (void *)mcp->__gregs[_REG_TPIDR];

	if (flags & _UC_FPU) {
		struct pcb * const pcb = lwp_getpcb(l);
		fpu_discard(l, true);
		pcb->pcb_fpregs = *(const struct fpreg *)&mcp->__fregs;
	}

	mutex_enter(p->p_lock);
	if (flags & _UC_SETSTACK)
		l->l_sigstk.ss_flags |= SS_ONSTACK;
	if (flags & _UC_CLRSTACK)
		l->l_sigstk.ss_flags &= ~SS_ONSTACK;
	mutex_exit(p->p_lock);

	return 0;
}

void
startlwp(void *arg)
{
	ucontext_t * const uc = arg;
	lwp_t * const l = curlwp;
	int error __diagused;

	error = cpu_setmcontext(l, &uc->uc_mcontext, uc->uc_flags);
	KASSERT(error == 0);

	kmem_free(uc, sizeof(*uc));
	userret(l);
}

void
cpu_need_resched(struct cpu_info *ci, struct lwp *l, int flags)
{
	KASSERT(kpreempt_disabled());

	if ((flags & RESCHED_KPREEMPT) != 0) {
#ifdef __HAVE_PREEMPTION
		if ((flags & RESCHED_REMOTE) != 0) {
			intr_ipi_send(ci->ci_kcpuset, IPI_KPREEMPT);
		}
#endif
		return;
	}
	if ((flags & RESCHED_REMOTE) != 0) {
#ifdef MULTIPROCESSOR
		intr_ipi_send(ci->ci_kcpuset, IPI_AST);
#endif
	} else {
		l->l_md.md_astpending = 1;
	}
}

void
cpu_need_proftick(struct lwp *l)
{
	KASSERT(kpreempt_disabled());
	KASSERT(l->l_cpu == curcpu());

	l->l_pflag |= LP_OWEUPC;
	l->l_md.md_astpending = 1;
}

void
cpu_signotify(struct lwp *l)
{

	KASSERT(kpreempt_disabled());

	if (l->l_cpu != curcpu()) {
#ifdef MULTIPROCESSOR
		intr_ipi_send(l->l_cpu->ci_kcpuset, IPI_AST);
#endif
	} else {
		l->l_md.md_astpending = 1;
	}
}

#ifdef __HAVE_PREEMPTION
bool
cpu_kpreempt_enter(uintptr_t where, int s)
{
	KASSERT(kpreempt_disabled());

#if 0
	if (where == (intptr_t)-2) {
		KASSERT(curcpu()->ci_mtx_count == 0);
		/*
		 * We must be called via kern_intr (which already checks for
		 * IPL_NONE so of course we call be preempted).
		 */
		return true;
	}
	/*
	 * We are called from KPREEMPT_ENABLE().  If we are at IPL_NONE,
	 * of course we can be preempted.  If we aren't, ask for a
	 * softint so that kern_intr can call kpreempt.
	 */
	if (s == IPL_NONE) {
		KASSERT(curcpu()->ci_mtx_count == 0);
		return true;
	}
	atomic_or_uint(curcpu()->ci_want_resched, RESCHED_KPREEMPT);
#endif
	return false;
}

void
cpu_kpreempt_exit(uintptr_t where)
{

	/* do nothing */
}

/*
 * Return true if preemption is disabled for MD reasons.  Must be called
 * with preemption disabled, and thus is only for diagnostic checks.
 */
bool
cpu_kpreempt_disabled(void)
{
	/*
	 * Any elevated IPL disables preemption.
	 */
	return curcpu()->ci_cpl > IPL_NONE;
}
#endif /* __HAVE_PREEMPTION */

#ifdef MULTIPROCESSOR
void
xc_send_ipi(struct cpu_info *ci)
{
	KASSERT(kpreempt_disabled());
	KASSERT(curcpu() != ci);

	intr_ipi_send(ci != NULL ? ci->ci_kcpuset : NULL, IPI_XCALL);
}

void
cpu_ipi(struct cpu_info *ci)
{
	KASSERT(kpreempt_disabled());
	KASSERT(curcpu() != ci);

	intr_ipi_send(ci != NULL ? ci->ci_kcpuset : NULL, IPI_GENERIC);
}

int
pic_ipi_shootdown(void *arg)
{
	/* may be populated in pmap.c */
	return 1;
}
#endif /* MULTIPROCESSOR */

#if NPSCI_FDT > 0 && defined(MULTIPROCESSOR) && defined(CLOCKINTR) && \
    !defined(ARMV83_PAC)
int aarch64_cpu_suspend(uint32_t, paddr_t);
void aarch64_cpu_resume(void);

struct psci_idle {
	struct clockintr wake;
	struct evcnt resumes;
	struct evcnt attempts;
	paddr_t entry;
	uint64_t min_ns;
	uint64_t cluster_ns;
	bool disabled;
};

/* Original PSCI format, power-down at affinity level 0 or 1. */
#define	PSCI_IDLE_CORE		__BIT(16)
#define	PSCI_IDLE_CLUSTER	(__BIT(16) | __BIT(24))

static struct psci_idle *idle_states[MAXCPUS];
static bool psci_cluster;

static int
sysctl_psci_cluster(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	bool enabled = atomic_load_relaxed(&psci_cluster);
	int error;

	node.sysctl_data = &enabled;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (enabled && !clockintr_wakeup_available())
		return ENODEV;
	atomic_store_relaxed(&psci_cluster, enabled);
	return 0;
}

static void
psci_idle(void)
{
	struct cpu_info * const ci = curcpu();
	struct psci_idle * const idle = idle_states[cpu_index(ci)];
	const bool allow_cluster = atomic_load_relaxed(&psci_cluster);
	uint64_t wait;
	int ret;

	if (idle == NULL || cold || idle->disabled ||
	    (CPU_IS_PRIMARY(ci) && !allow_cluster) ||
	    aarch64_intr_resume == NULL ||
	    ci->ci_gic_sgir == 0 ||
	    __SHIFTOUT(reg_currentel_read(), CURRENTEL_EL) != 1 ||
	    (reg_mdscr_el1_read() & MDSCR_SS) != 0 ||
	    reg_pmintenset_el1_read() != 0 ||
	    (reg_pmcntenset_el0_read() & ~PMCNTEN_C) != 0) {
		aarch64_cpu_idle_wfi();
		return;
	}
	wait = clockintr_idle_delegate(&idle->wake, idle->min_ns);
	if (wait == 0) {
		aarch64_cpu_idle_wfi();
		return;
	}

	/* Release lazy FP/SIMD ownership before power is removed. */
	pcu_save_all_on_cpu();
	idle->attempts.ev_count++;
	/* Firmware coordinates the common state across CPUs. */
	const bool cluster = allow_cluster && idle->cluster_ns != 0 &&
	    wait >= idle->cluster_ns;
	ret = aarch64_cpu_suspend(cluster ? PSCI_IDLE_CLUSTER : PSCI_IDLE_CORE,
	    idle->entry);
	if (ret == 1) {
		aarch64_intr_resume(ci);
		aarch64_pan_init(false);
#ifdef DDB
		db_machdep_cpu_resume();
#endif
		idle->resumes.ev_count++;
	} else if (ret < 0) {
		if (cluster)
			atomic_store_relaxed(&psci_cluster, false);
		else
			idle->disabled = true;
		aprint_error_dev(ci->ci_dev, "PSCI CPU_SUSPEND error %d\n", ret);
	}
	clockintr_idle_reclaim(&idle->wake);
	if (ret < 0)
		aarch64_cpu_idle_wfi();
}

void
aarch64_psci_idle_init(struct cpu_info *ci, uint32_t state, uint32_t min_us)
{
	struct psci_idle *idle;
	paddr_t entry;

	if (ci == NULL || cpu_index(ci) >= MAXCPUS ||
	    (state != PSCI_IDLE_CORE && state != PSCI_IDLE_CLUSTER) ||
	    (CPU_IS_PRIMARY(ci) && state != PSCI_IDLE_CLUSTER) ||
	    !psci_available() ||
	    psci_version() < __SHIFTIN(1, PSCI_VERSION_MAJOR) ||
	    psci_cpu_suspend_features() != 0 ||
	    !pmap_extract(pmap_kernel(), (vaddr_t)aarch64_cpu_resume, &entry))
		return;
	const u_int pmuver = __SHIFTOUT(ci->ci_id.ac_aa64dfr0,
	    ID_AA64DFR0_EL1_PMUVER);
	if (pmuver == ID_AA64DFR0_EL1_PMUVER_NONE ||
	    pmuver == ID_AA64DFR0_EL1_PMUVER_IMPL)
		return;

	idle = idle_states[cpu_index(ci)];
	if (idle != NULL) {
		if (state == PSCI_IDLE_CLUSTER && !CPU_IS_PRIMARY(ci))
			idle->cluster_ns = (uint64_t)min_us * 1000;
		return;
	}
	if (!CPU_IS_PRIMARY(ci) && state != PSCI_IDLE_CORE)
		return;
	idle = kmem_zalloc(sizeof(*idle), KM_SLEEP);
	idle->entry = entry;
	idle->min_ns = (uint64_t)min_us * 1000;
	if (CPU_IS_PRIMARY(ci)) {
		idle->cluster_ns = idle->min_ns;
		sysctl_createv(NULL, 0, NULL, NULL,
		    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_BOOL,
		    "psci_cluster", SYSCTL_DESCR("Allow PSCI cluster idle"),
		    sysctl_psci_cluster, 0, NULL, sizeof(psci_cluster),
		    CTL_MACHDEP, CTL_CREATE, CTL_EOL);
	}
	evcnt_attach_dynamic(&idle->resumes, EVCNT_TYPE_MISC, NULL,
	    ci->ci_cpuname, "psci resumes");
	evcnt_attach_dynamic(&idle->attempts, EVCNT_TYPE_MISC, NULL,
	    ci->ci_cpuname, "psci attempts");
	idle_states[cpu_index(ci)] = idle;
	arm_cpu_idle = psci_idle;
	aprint_normal_dev(ci->ci_dev, "PSCI idle %#x, minimum %u us\n",
	    state, min_us);
}
#endif

void
cpu_idle(void)
{
	struct cpu_info * const ci = curcpu();
	const register_t daif = daif_disable(DAIF_I | DAIF_F);

	/*
	 * idle_loop() looks for work with interrupts enabled.  An
	 * interrupt taken after that look may have made an LWP runnable
	 * here, and wfi would then sleep until the next interrupt, often
	 * the next clock tick.  Look again with interrupts masked: an
	 * interrupt arriving from now on stays pending and ends wfi at
	 * once.  x86_cpu_idle_halt() does the same.
	 */
	if (__predict_true(ci->ci_want_resched == 0))
		arm_cpu_idle();
	reg_daif_write(daif);
}
