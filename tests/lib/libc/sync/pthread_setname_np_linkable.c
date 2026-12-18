/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Link without libpthread to check the weak symbol in libc.so.12.
 * NetBSD src 9c18c8fd762 dropped the _np suffix from the stub only.
 * Linking with libpthread would hide the missing symbol.
 */
#include <pthread.h>

int
main(void)
{

	return pthread_setname_np(pthread_self(), "test", NULL);
}
