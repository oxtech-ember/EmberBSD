/* SPDX-License-Identifier: BSD-2-Clause */

/* Check that libc supplies the thread name stub without libpthread. */
#include <pthread.h>

int
main(void)
{

	return pthread_setname_np(pthread_self(), "test", NULL);
}
