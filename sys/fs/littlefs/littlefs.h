/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */

#ifndef _FS_LITTLEFS_H_
#define _FS_LITTLEFS_H_

#include <fs/littlefs/littlefs_kernel.h>
#include <fs/littlefs/littlefs_format.h>
#include <fs/littlefs/littlefs_mount.h>
#include <sys/mutex.h>
#include <sys/device.h>
#include <sys/queue.h>
#include <miscfs/genfs/genfs_node.h>
#include <lfs.h>

struct littlefs_node;
struct littlefs_entry {
	LIST_ENTRY(littlefs_entry) link;
	uint64_t ino;
	char *path;
	size_t pathlen;
	unsigned refs;
	bool removed;
	bool fresh;		/* attr, type and size are as on the medium */
	uint8_t type;
	lfs_size_t size;
	struct littlefs_bsd_attr attr;
	struct littlefs_node *node;
};

struct littlefs_mount {
	struct mount *mp;
	struct vnode *devvp;
	kmutex_t lock;		/* upstream instance and entry registry */
	lfs_t lfs;
	struct lfs_config cfg;
	void *readbuf, *progbuf, *lookbuf;
	uint64_t nextino;
	uint32_t freeblocks;	/* or fewer than there are, see littlefs_space.c */
	uint8_t *usedmap;	/* one bit for each block, to count them */
	uint32_t reserved;	/* blocks, for all nodes */
	LIST_HEAD(, littlefs_entry) entries;
	device_t flashdev;	/* generic flash(4), NULL for block devices */
	uint64_t mediasize;
	int openflags;
	bool readonly, writeprotected;
};

struct littlefs_node {
	struct genfs_node gen;
	struct littlefs_entry *entry;
	struct littlefs_mount *mount;
	struct vnode *vp;
	struct lockf *lockf;
	struct littlefs_bsd_attr attr;
	lfs_file_t file;
	lfs_dir_t dir;
	struct lfs_file_config filecfg;
	struct lfs_attr fileattr;
	uint8_t attrbuf[LITTLEFS_BSD_SIZE];
	void *filebuf;
	bool fileopen, diropen, writable, metadirty;
	volatile unsigned updates;
	/* The changes in the page cache, see littlefs_space.c. */
	uint32_t reserved;	/* blocks for all changes and the chain */
	uint32_t chain;		/* blocks to complete a chain out of sequence */
	uint64_t low;		/* first page with a change, if there is one */
	uint64_t next;		/* the end of the last change */
	uint64_t pendingsize;	/* of the file, with the changes */
	bool sequence;		/* each change follows the one before */
	size_t changed;		/* bytes since the last fsync */
	int storeerror;		/* for the next fsync */
	kmutex_t storelock;	/* one thread stores pages, before lock */
	struct lwp *storer;	/* it stores the pages in sequence */
	unsigned storewaiters;	/* threads in littlefs_putpages() */
};

#define VFSTOLITTLEFS(mp) ((struct littlefs_mount *)(mp)->mnt_data)
#define VTOLITTLEFS(vp) ((struct littlefs_node *)(vp)->v_data)
#define LITTLEFS_UPDATE_CHANGED 4

extern int (**littlefs_vnodeop_p)(void *);
extern int (**littlefs_specop_p)(void *);
extern int (**littlefs_fifoop_p)(void *);
extern const struct genfs_ops littlefs_genfsops;

int littlefs_error(int);
int littlefs_readattr(struct littlefs_mount *, const char *,
    struct littlefs_bsd_attr *, struct lfs_info *);
int littlefs_read_direntry_attr(struct littlefs_node *,
    struct littlefs_bsd_attr *, const struct lfs_info *);
int littlefs_writeattr(struct littlefs_node *);
int littlefs_getpath(struct mount *, const char *, struct vnode **);
int littlefs_getchild(struct littlefs_node *, const char *, size_t, struct vnode **);
int littlefs_entry_hold_path(struct littlefs_mount *, const char *,
    struct littlefs_entry **);
int littlefs_entry_vnode(struct littlefs_mount *, struct littlefs_entry *,
    struct vnode **);
void littlefs_entry_drop(struct littlefs_mount *, struct littlefs_entry *);
int littlefs_childpath(struct littlefs_node *, const char *, size_t, char *);
int littlefs_node_sync(struct littlefs_node *);
int littlefs_writable(struct littlefs_node *);
void littlefs_touch(struct littlefs_node *, unsigned);
void littlefs_update_times(struct littlefs_node *);
int littlefs_count_free(struct littlefs_mount *);
int littlefs_metadata_space(struct littlefs_mount *);
void littlefs_metadata_changed(struct littlefs_mount *);
int littlefs_reserve(struct littlefs_node *, uint64_t, uint64_t, uint64_t);
void littlefs_stored(struct littlefs_node *, uint64_t, uint64_t);
bool littlefs_in_chain(const struct littlefs_node *);
int littlefs_store_space(struct littlefs_node *, uint64_t, size_t, bool);
int littlefs_sync_device(const struct lfs_config *);
int littlefs_device_init(struct littlefs_mount *, uint32_t);
void littlefs_device_fini(struct littlefs_mount *);

#endif
