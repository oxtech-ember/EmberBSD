/*	$NetBSD$	*/

/*
 * Copyright (c) 2026 The aiBSD contributors
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * FreeBSD's <sys/_types.h>, which its _ctype.h includes.  localedef's
 * bootstrap _ctype.h defines the one type that header uses (__ct_rune_t)
 * before including it.  What remains is for building on glibc hosts,
 * whose <ctype.h> defines a __isctype macro that clashes with the
 * function _ctype.h declares, and whose <sys/cdefs.h> has no __pure.
 */
#ifndef _LOCALEDEF_SYS__TYPES_H_
#define _LOCALEDEF_SYS__TYPES_H_

#if defined(__APPLE__)
#include_next <sys/_types.h>
#endif

#undef __isctype
#ifndef __pure
#define __pure	__attribute__((__pure__))
#endif

#endif /* _LOCALEDEF_SYS__TYPES_H_ */
