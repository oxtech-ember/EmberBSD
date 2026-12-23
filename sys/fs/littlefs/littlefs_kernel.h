/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _FS_LITTLEFS_KERNEL_H_
#define _FS_LITTLEFS_KERNEL_H_

#include <sys/param.h>
#include <sys/systm.h>
#include <fs/littlefs/littlefs_namespace.h>

/* Mount and vnode objects own all upstream cache buffers. */
#define LFS_NO_MALLOC
#define LFS_NO_DEBUG
#define LFS_NO_WARN
#define LFS_NO_ERROR
#define LFS_ASSERT(test)	KASSERT(test)

/*
 * Each directory search checks the CRC of all metadata that it reads.  The
 * kernel function has the same polynomial, but inverts its input and result.
 * It also returns 0 for a null buffer, which littlefs uses for empty tags.
 */
#define LFS_CRC(crc, buffer, size)					\
	((size) == 0 ? (crc) : ~crc32(~(crc), (buffer), (size)))

#endif /* _FS_LITTLEFS_KERNEL_H_ */
