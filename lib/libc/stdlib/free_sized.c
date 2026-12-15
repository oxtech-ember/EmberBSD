/*-
 * Copyright (c) 2026 The aiBSD contributors
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/cdefs.h>

#include "namespace.h"

#include <stdlib.h>

/*
 * The size and alignment are optional hints to the allocator.
 * Call the program's free directly, including on the first call from
 * a replacement allocator.  Symbol lookup can itself allocate memory.
 */
void
free_sized(void *ptr, size_t size)
{

	(void)size;
	free(ptr);
}

void
free_aligned_sized(void *ptr, size_t alignment, size_t size)
{

	(void)alignment;
	(void)size;
	free(ptr);
}
