/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef SYSINST_BUILD_IDENTITY_H
#define SYSINST_BUILD_IDENTITY_H

#include <stdbool.h>
#include <string.h>

/* newvers.sh terminates each BUILDINFO line with a newline. */
static inline bool
profile_build_id(const char *info, size_t size, char id[41])
{
	static const char prefix[] = "EmberBSD:";
	const size_t start = sizeof(prefix) - 1;

	if (size != start + 40 + 2 || memcmp(info, prefix, start) != 0 ||
	    info[size - 2] != '\n' || info[size - 1] != '\0' ||
	    strspn(info + start, "0123456789abcdef") != 40)
		return false;
	memcpy(id, info + start, 40);
	id[40] = '\0';
	return true;
}

#endif
