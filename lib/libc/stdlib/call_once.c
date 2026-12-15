/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * call_once (C23 7.28.2.1).  C23 7.24 also declares it in <stdlib.h>,
 * so a program that does not link libpthread must find it in libc.
 * thr_once is libc's own once routine: single-threaded until
 * libpthread is loaded, then pthread_once.  libpthread keeps its
 * call_once for existing binaries; both behave the same.
 */

/* <stdlib.h> declares call_once for C23 only; libc builds as C11. */
#define	_ISOC23_SOURCE

#include <sys/cdefs.h>

#include "namespace.h"
#include "reentrant.h"

#include <assert.h>
#include <stdlib.h>

void
call_once(once_flag *flag, void (*func)(void))
{

	_DIAGASSERT(flag != NULL);
	_DIAGASSERT(func != NULL);

	(void)thr_once(flag, func);
}
