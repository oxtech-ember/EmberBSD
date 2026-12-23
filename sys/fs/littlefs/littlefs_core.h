/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _FS_LITTLEFS_CORE_H_
#define _FS_LITTLEFS_CORE_H_

#include <lfs.h>

/* Additions to the upstream interface.  They return the size of the data. */
lfs_ssize_t littlefs_stat_attr(lfs_t *, const char *, struct lfs_info *,
    uint8_t, void *, lfs_size_t);
lfs_ssize_t littlefs_direntry_attr(lfs_t *, lfs_dir_t *, uint8_t, void *,
    lfs_size_t);
lfs_ssize_t littlefs_file_read_at(lfs_t *, lfs_file_t *, lfs_off_t, void *,
    lfs_size_t);

#endif /* _FS_LITTLEFS_CORE_H_ */
