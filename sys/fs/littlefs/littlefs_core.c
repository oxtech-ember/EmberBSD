/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

/* The upstream implementation is supplied by the common Ports producer. */
#include <fs/littlefs/littlefs_kernel.h>
#include <lfs.c>
#include <fs/littlefs/littlefs_core.h>

/* The caller holds the mount lock, and LFS_THREADSAFE is not defined. */
static lfs_ssize_t
littlefs_mdir_attr(lfs_t *lfs, lfs_mdir_t *dir, uint16_t id, uint8_t type,
    void *buffer, lfs_size_t size)
{
	lfs_stag_t tag;

	tag = lfs_dir_get(lfs, dir, LFS_MKTAG(0x7ff, 0x3ff, 0),
	    LFS_MKTAG(LFS_TYPE_USERATTR + type, id,
	    lfs_min(size, lfs->attr_max)), buffer);
	if (tag < 0)
		return tag == LFS_ERR_NOENT ? LFS_ERR_NOATTR : tag;
	return lfs_tag_size(tag);
}

/*
 * lfs_stat() and lfs_getattr() with one search.  Each search reads all
 * metadata of every directory in the path.
 */
lfs_ssize_t
littlefs_stat_attr(lfs_t *lfs, const char *path, struct lfs_info *info,
    uint8_t type, void *buffer, lfs_size_t size)
{
	lfs_mdir_t cwd;
	lfs_stag_t tag;
	uint16_t id;
	int error;

	tag = lfs_dir_find(lfs, &cwd, &path, NULL);
	if (tag < 0)
		return tag;
	if (strchr(path, '/') != NULL && lfs_tag_type3(tag) != LFS_TYPE_DIR)
		return LFS_ERR_NOTDIR;
	id = lfs_tag_id(tag);
	error = lfs_dir_getinfo(lfs, &cwd, id, info);
	if (error)
		return error;
	if (id == 0x3ff) {
		/* The attributes of the root are in its first entry. */
		id = 0;
		error = lfs_dir_fetch(lfs, &cwd, lfs->root);
		if (error)
			return error;
	}
	return littlefs_mdir_attr(lfs, &cwd, id, type, buffer, size);
}

/*
 * Read an attribute of the entry that the last lfs_dir_read() returned.  The
 * directory position holds its metadata, so this needs no search.  "." and
 * ".." have no entry.
 */
lfs_ssize_t
littlefs_direntry_attr(lfs_t *lfs, lfs_dir_t *dir, uint8_t type, void *buffer,
    lfs_size_t size)
{

	LFS_ASSERT(dir->pos > 2 && dir->id > 0);
	return littlefs_mdir_attr(lfs, &dir->m, dir->id - 1, type, buffer,
	    size);
}
