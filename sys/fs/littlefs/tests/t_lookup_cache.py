#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Check the name cache use of littlefs lookups and creations."""

import argparse
import pathlib
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--cc", required=True)
parser.add_argument("--cc-flag", action="append", default=[])
parser.add_argument("--out-dir", required=True)
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parents[4]
source = (root / "sys/fs/littlefs/littlefs_vnops.c").read_text()
start = source.index("static int\nlittlefs_lookup(void *v)")
lookup = source[start:source.index("\n}\n", start) + 3]
# A new name must first remove its negative entry: cache_enter() ignores names
# without MAKEENTRY.
start = source.index("static int\nlittlefs_construct(")
construct = source[start:source.index("\n}\n", start)]
purge = construct.index("cache_purge1(dvp, cnp->cn_nameptr, cnp->cn_namelen, 0);")
assert construct.index("mutex_exit(&lm->lock);") < purge
assert purge < construct.index("cache_enter(dvp, *vpp,")
# So must a rename, also when it fails after it made the new name.
rename = (root / "sys/fs/littlefs/littlefs_rename.c").read_text()
start = rename.index("static int\nlittlefs_do_rename(")
rename = rename[start:rename.index("\n}\n", start)]
assert "PNBUF_PUT(path);\n\t/*" in rename
assert "\n\tgenfs_rename_cache_purge(fdvp, fvp, tdvp, tvp);\n\treturn error;" \
    in rename
# A removal can also fail after the name is gone.
start = source.index("\nlittlefs_remove_node(")
remove = source[start:source.index("\n}\n", start)]
assert remove.endswith("\n\tcache_purge(vp);\n\treturn error;")

fixture = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define EJUSTRETURN (-2)
#define VEXEC 1
#define VWRITE 2
#define ISLASTCN 1
#define MAKEENTRY 2
enum { LOOKUP, CREATE, DELETE, RENAME };
struct vnode { int id; };
struct littlefs_node { int id; };
struct componentname { int cn_nameiop, cn_flags; void *cn_cred;
	const char *cn_nameptr; size_t cn_namelen; };
struct vop_lookup_v2_args { struct vnode *a_dvp, **a_vpp;
	struct componentname *a_cnp; };
static struct littlefs_node node;
static struct vnode file = { 7 };
#define VTOLITTLEFS(vp) ((void)(vp), &node)

static int searches, result, access_error;
static bool cached;
static struct vnode *cached_vp;
static int
VOP_ACCESS(struct vnode *vp, int mode, void *cred)
{
	(void)vp;
	(void)cred;
	return mode == VWRITE ? access_error : 0;
}
static bool
cache_lookup(struct vnode *dvp, const char *name, size_t len, int op,
    int flags, int *white, struct vnode **vpp)
{
	(void)dvp;
	(void)white;
	assert((op == LOOKUP || op == CREATE || !(flags & ISLASTCN)) &&
	    len == 1 && name[0] == 'x');
	/* As in vfs_cache.c: a creation removes an entry without a vnode. */
	if (cached && cached_vp == NULL && op == CREATE && (flags & ISLASTCN))
		cached = false;
	if (cached)
		*vpp = cached_vp;
	return cached;
}
static void
cache_enter(struct vnode *dvp, struct vnode *vp, const char *name,
    size_t len, int flags)
{
	(void)dvp;
	(void)name;
	(void)len;
	if (flags & MAKEENTRY) {
		cached = true;
		cached_vp = vp;
	}
}
static int
littlefs_getchild(struct littlefs_node *n, const char *name, size_t len,
    struct vnode **vpp)
{
	(void)n;
	(void)name;
	(void)len;
	searches++;
	*vpp = result == 0 ? &file : NULL;
	return result;
}
"""
fixture += lookup + r"""
static struct vnode *found;
static int
look(int op, int flags)
{
	struct vnode dvp = { 1 };
	struct componentname cn = { op, flags, NULL, "x", 1 };
	struct vop_lookup_v2_args args = { &dvp, &found, &cn };

	return littlefs_lookup(&args);
}

int
main(void)
{
	/* A name that does not exist is searched for only once. */
	result = ENOENT;
	assert(look(LOOKUP, ISLASTCN | MAKEENTRY) == ENOENT && searches == 1);
	assert(cached && cached_vp == NULL);
	assert(look(LOOKUP, ISLASTCN | MAKEENTRY) == ENOENT && searches == 1);
	assert(found == NULL);
	/* The preparation of a new name removes the entry and makes none. */
	assert(look(CREATE, ISLASTCN | MAKEENTRY) == EJUSTRETURN && !cached);
	access_error = EACCES;
	assert(look(RENAME, ISLASTCN | MAKEENTRY) == EACCES && !cached);
	assert(look(DELETE, ISLASTCN | MAKEENTRY) == ENOENT && !cached);
	/* Another error is not the absence of the name. */
	result = EIO;
	assert(look(LOOKUP, ISLASTCN | MAKEENTRY) == EIO && !cached);
	/* An existing name goes to the cache as before. */
	result = 0;
	searches = 0;
	assert(look(LOOKUP, ISLASTCN | MAKEENTRY) == 0 && found == &file);
	assert(cached && cached_vp == &file);
	assert(look(LOOKUP, ISLASTCN | MAKEENTRY) == 0 && searches == 1);
	/* Opening an existing file with O_CREAT does not search again. */
	assert(look(CREATE, ISLASTCN | MAKEENTRY) == 0 && searches == 1);
	assert(found == &file);
	/* Nor does a directory on the way to a name to remove or rename. */
	assert(look(DELETE, MAKEENTRY) == 0 && look(RENAME, MAKEENTRY) == 0);
	assert(searches == 1);
	/* The last name of a removal or rename is always searched for. */
	assert(look(DELETE, ISLASTCN) == 0 && searches == 2);
	assert(look(RENAME, ISLASTCN) == 0 && searches == 3);
	puts("littlefs name cache handling passed");
	return 0;
}
"""
out = pathlib.Path(args.out_dir).resolve()
out.mkdir(parents=True, exist_ok=True)
cfile, exe = out / "t_lookup_cache.c", out / "t_lookup_cache"
cfile.write_text(fixture)
subprocess.run([args.cc, *args.cc_flag, "-std=c11", "-Wall", "-Wextra",
                "-Werror", "-g", "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all", str(cfile), "-o", str(exe)],
               check=True)
subprocess.run([str(exe)], check=True)
