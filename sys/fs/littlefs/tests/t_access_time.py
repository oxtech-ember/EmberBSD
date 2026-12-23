#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Check which time updates make littlefs write metadata to the medium."""

import argparse
import pathlib
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--cc", required=True)
parser.add_argument("--cc-flag", action="append", default=[])
parser.add_argument("--out-dir", required=True)
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parents[4]
source = (root / "sys/fs/littlefs/littlefs_vfsops.c").read_text()


def function(head):
    start = source.index(head)
    return source[start:source.index("\n}\n", start) + 3]


fixture = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define KASSERT assert
#define VREG 1
#define MNT_RDONLY 1
#define MNT_NOATIME 2
#define GOP_UPDATE_ACCESSED 1
#define GOP_UPDATE_MODIFIED 2
#define LITTLEFS_UPDATE_CHANGED 4
#define LITTLEFS_BSD_ATTR 0x42
#define mutex_owned(l) (*(l) == 1)
#define atomic_or_uint(p, v) ((void)(*(p) |= (v)))

struct mount { int mnt_flag; };
struct vnode { int v_type; struct mount *v_mount; };
struct attr { uint32_t mode; int64_t atime, mtime, ctime;
	uint32_t atimensec, mtimensec, ctimensec; };
struct entry { bool removed; const char *path; };
struct littlefs_mount { int lock, lfs; bool readonly; };
struct littlefs_node { struct littlefs_mount *mount; struct vnode *vp;
	struct entry *entry; struct attr attr; unsigned updates; int file;
	bool fileopen, writable, metadirty; uint8_t attrbuf[80]; };

static int writes, filesyncs;
static struct attr stored;
static time_t clock_now = 100;

static unsigned
atomic_swap_uint(unsigned *p, unsigned v)
{
	unsigned old = *p;

	*p = v;
	return old;
}
static void
vfs_timestamp(struct timespec *ts)
{
	*ts = (struct timespec){ .tv_sec = clock_now };
}
static int littlefs_error(int e) { return e; }
static int
littlefs_bsd_encode(uint8_t *buf, const struct attr *a)
{
	memcpy(buf, a, sizeof(*a));
	return 0;
}
static int
lfs_setattr(int *lfs, const char *path, int type, const void *buf, size_t len)
{
	(void)lfs;
	assert(!strcmp(path, "f") && type == LITTLEFS_BSD_ATTR && len == 80);
	memcpy(&stored, buf, sizeof(stored));
	writes++;
	return 0;
}
static void littlefs_metadata_changed(struct littlefs_mount *m) { (void)m; }
static int lfs_file_sync(int *l, int *f) { (void)l; (void)f; filesyncs++; return 0; }
"""
fixture += "\n".join(function(x) for x in (
    "int\nlittlefs_writeattr(", "void\nlittlefs_update_times(",
    "int\nlittlefs_node_sync(", "void\nlittlefs_touch("))
fixture += r"""
int
main(void)
{
	struct mount mp = { 0 };
	struct vnode vp = { VREG, &mp };
	struct littlefs_mount lm = { .lock = 1 };
	struct entry entry = { false, "f" };
	struct littlefs_node node = { .mount = &lm, .vp = &vp,
	    .entry = &entry, .attr = { .mode = 0755 } };

	_Static_assert(sizeof(struct attr) <= sizeof(node.attrbuf), "attr");
	/* Repeated reads change the time in memory and write nothing. */
	for (int i = 0; i < 3; i++) {
		littlefs_touch(&node, GOP_UPDATE_ACCESSED);
		assert(littlefs_node_sync(&node) == 0);
	}
	assert(writes == 0 && node.attr.atime == 100 && !node.metadirty);
	/* A change writes all times once, with the access time. */
	clock_now = 200;
	littlefs_touch(&node, GOP_UPDATE_MODIFIED);
	assert(littlefs_node_sync(&node) == 0 && writes == 1);
	assert(stored.atime == 100 && stored.mtime == 200 && stored.ctime == 200);
	assert(littlefs_node_sync(&node) == 0 && writes == 1);
	clock_now = 300;
	littlefs_touch(&node, LITTLEFS_UPDATE_CHANGED | GOP_UPDATE_ACCESSED);
	assert(littlefs_node_sync(&node) == 0 && writes == 2);
	assert(stored.atime == 300 && stored.mtime == 200 && stored.ctime == 300);
	/* A read after an unwritten change does not cancel that change. */
	littlefs_touch(&node, GOP_UPDATE_MODIFIED);
	littlefs_update_times(&node);
	littlefs_touch(&node, GOP_UPDATE_ACCESSED);
	assert(littlefs_node_sync(&node) == 0 && writes == 3);
	/* An open file still gets its data synchronization. */
	node.fileopen = node.writable = true;
	littlefs_touch(&node, GOP_UPDATE_ACCESSED);
	assert(littlefs_node_sync(&node) == 0 && writes == 3 && filesyncs == 1);
	/* noatime and read-only mounts keep the times. */
	clock_now = 400;
	mp.mnt_flag = MNT_NOATIME;
	littlefs_touch(&node, GOP_UPDATE_ACCESSED);
	mp.mnt_flag = MNT_RDONLY;
	littlefs_touch(&node, GOP_UPDATE_MODIFIED);
	assert(littlefs_node_sync(&node) == 0 && writes == 3);
	assert(node.attr.atime == 300 && node.attr.mtime == 300);
	puts("littlefs access time handling passed");
	return 0;
}
"""
out = pathlib.Path(args.out_dir).resolve()
out.mkdir(parents=True, exist_ok=True)
cfile, exe = out / "t_access_time.c", out / "t_access_time"
cfile.write_text(fixture)
subprocess.run([args.cc, *args.cc_flag, "-std=c11", "-D_DEFAULT_SOURCE",
                "-Wall", "-Wextra", "-Werror", "-g",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                str(cfile), "-o", str(exe)], check=True)
subprocess.run([str(exe)], check=True)
