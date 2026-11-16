/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: dist618/drm/i915/i915_memcpy.c (the calls, in pairs
 * around SSE copies) and sys/arch/x86/include/fpu.h of this kernel; the GPL original was
 * not read.
 *
 * kernel_fpu_begin and kernel_fpu_end of the 6.18 sources: the FPU of the kernel
 * (fpu_kern_enter and fpu_kern_leave).  The state of the thread that is interrupted is
 * saved and restored, the registers are zero inside; the section raises to IPL_VM,
 * must be short and cannot be nested.  x86 only: the other architectures have no
 * caller (i915_memcpy.c takes the path when the CPU has SSE4.1).
 */

#include <sys/cdefs.h>
#include <sys/param.h>

#if defined(__x86_64__) || defined(__i386__)

#include <x86/fpu.h>

void	kernel_fpu_begin(void);
void	kernel_fpu_end(void);

void
kernel_fpu_begin(void)
{

	fpu_kern_enter();
}

void
kernel_fpu_end(void)
{

	fpu_kern_leave();
}

#endif
