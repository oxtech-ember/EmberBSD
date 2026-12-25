/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * The string functions come from FreeBSD's lib/libc/amd64/string.
 * Keep the strong public aliases of the EmberBSD libc ABI.
 * Each file has several versions of its function:
 * "scalar" (integer registers only), "baseline" (SSE2) and sometimes
 * "x86_64_v2" (SSE4.2).  FreeBSD chooses one when the program starts.
 *
 * Every amd64 processor has SSE2, so for all but strspn and strcspn
 * there is nothing to choose: assemble the baseline version under the
 * function's own name and leave out the others.  strspn and strcspn have
 * no baseline version; they get the SSE4.2 one if libc is built for a
 * processor level that has it (X86_64_LEVEL), else the scalar one.
 *
 * The dynamic loader must not use these: it runs while the vector
 * registers hold a program's arguments.  See libexec/ld.elf_so.
 */

#ifndef _LIBC_AMD64_ARCHLEVEL_H_
#define	_LIBC_AMD64_ARCHLEVEL_H_

#include <machine/asm.h>
#ifndef __CTASSERT
#define	__CTASSERT(x)
#define	_LIBC_UNDEF_CTASSERT
#endif
#include <machine/param.h>
#ifdef _LIBC_UNDEF_CTASSERT
#undef	__CTASSERT
#undef	_LIBC_UNDEF_CTASSERT
#endif

/* From <machine/param.h>, where a file includes it. */
#ifndef PAGE_SIZE
#define	PAGE_SIZE			NBPG
#endif

#define	CNAME(x)			_C_LABEL(x)

#define	ARCHFUNCS(func)
#define	ARCHFUNC(func, level)
#define	NOARCHFUNC
#define	ENDARCHFUNCS(func)

#define	_ARCH_USE(func)			ENTRY(func); .cfi_startproc
#define	_ARCH_ENDUSE(func)		.cfi_endproc; END(func)
#define	_ARCH_OMIT(func)		.if 0
#define	_ARCH_ENDOMIT(func)		.endif

#define	_ARCH_baseline(func)		_ARCH_USE(func)
#define	_ARCH_END_baseline(func)	_ARCH_ENDUSE(func)

#if defined(ARCHLEVEL_NO_BASELINE) && !defined(__SSE4_2__)
#define	_ARCH_scalar(func)		_ARCH_USE(func)
#define	_ARCH_END_scalar(func)		_ARCH_ENDUSE(func)
#define	_ARCH_x86_64_v2(func)		_ARCH_OMIT(func)
#define	_ARCH_END_x86_64_v2(func)	_ARCH_ENDOMIT(func)
#else
#define	_ARCH_scalar(func)		_ARCH_OMIT(func)
#define	_ARCH_END_scalar(func)		_ARCH_ENDOMIT(func)
#define	_ARCH_x86_64_v2(func)		_ARCH_USE(func)
#define	_ARCH_END_x86_64_v2(func)	_ARCH_ENDUSE(func)
#endif

#define	ARCHENTRY(func, level)		_ARCH_##level(func)
#define	ARCHEND(func, level)		_ARCH_END_##level(func)

#endif	/* !_LIBC_AMD64_ARCHLEVEL_H_ */
