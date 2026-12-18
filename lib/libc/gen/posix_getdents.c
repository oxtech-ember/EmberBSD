/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/* POSIX posix_getdents: read directory entries from a descriptor. */

#include <sys/cdefs.h>

#include "namespace.h"

#include <sys/stat.h>

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <unistd.h>

/* The two structures are one: the kernel's records go out as they are. */
__CTASSERT(sizeof(struct posix_dent) == sizeof(struct dirent));
__CTASSERT(offsetof(struct posix_dent, d_ino) ==
    offsetof(struct dirent, d_fileno));
__CTASSERT(offsetof(struct posix_dent, d_reclen) ==
    offsetof(struct dirent, d_reclen));
__CTASSERT(offsetof(struct posix_dent, d_type) ==
    offsetof(struct dirent, d_type));
__CTASSERT(offsetof(struct posix_dent, d_name) ==
    offsetof(struct dirent, d_name));

/*
 * Enough for any entry, and for a whole directory block of file
 * systems that read whole blocks.
 */
#define	PROBE_SIZE	(2 * sizeof(struct dirent))

ssize_t
posix_getdents(int fd, void *buf, size_t nbyte, int flags)
{
	char probe[PROBE_SIZE] __aligned(__alignof(struct dirent));
	struct stat st;
	off_t off;
	int n, e;

	if (flags != 0) {
		errno = EINVAL;
		return -1;
	}
	if (nbyte > INT_MAX)
		nbyte = INT_MAX;
	n = getdents(fd, buf, nbyte);
	if (n != -1 || errno != EINVAL)
		return n;

	/*
	 * The kernel says EINVAL both for a file that is no directory
	 * and for an offset that is no entry, and some file systems
	 * also for a buffer too small: POSIX wants ENOTDIR, ENOENT and
	 * EINVAL.  A read with room for any entry tells the last two
	 * apart; the offset, which a failed read leaves alone, is put
	 * back.
	 */
	if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		return -1;
	}
	e = ENOENT;
	if (nbyte < sizeof(probe) && (off = lseek(fd, 0, SEEK_CUR)) != -1) {
		if (getdents(fd, probe, sizeof(probe)) != -1)
			e = EINVAL;
		(void)lseek(fd, off, SEEK_SET);
	}
	errno = e;
	return -1;
}
