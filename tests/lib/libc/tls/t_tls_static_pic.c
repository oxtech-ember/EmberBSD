/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Compiled as for a shared library: finds the variables with
 * __tls_get_addr() where the linker doesn't replace the calls.
 */

#include <sys/cdefs.h>
#include <sys/tls.h>

#ifdef __HAVE_NO___THREAD
#define	__thread
#endif

extern __thread int var1;
extern __thread int var2;
static __thread int local = 3;

int *pic_var1(void);
int *pic_var2(void);
int *pic_local(void);

int *
pic_var1(void)
{
	return &var1;
}

int *
pic_var2(void)
{
	return &var2;
}

int *
pic_local(void)
{
	return &local;
}
