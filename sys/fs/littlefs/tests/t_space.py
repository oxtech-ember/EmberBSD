#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Check the reservation of blocks with the upstream littlefs code.

Files get their data later than their size, in random order between the files.
A write that got its reservation must never run out of space.
"""

import argparse
import pathlib
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--cc", required=True)
parser.add_argument("--cc-flag", action="append", default=[])
parser.add_argument("--littlefs-source", required=True, type=pathlib.Path)
parser.add_argument("--out-dir", required=True)
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parents[4]
source = (root / "sys/fs/littlefs/littlefs_space.c").read_text()
source = source.replace("#include <fs/littlefs/littlefs.h>\n", "")
io = (root / "sys/fs/littlefs/littlefs_io.c").read_text()
start = io.index("static int\nlittlefs_device_erase(")
assert "lm->freeblocks--;" in io[start:io.index("\n}\n", start)]

core = (root / "sys/fs/littlefs/littlefs_core.c").read_text()
start = core.index("lfs_ssize_t\nlittlefs_file_read_at(")
read_at = core[start:core.index("\n}\n", start) + 3]

fixture = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lfs.c"
#define KASSERT assert
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define howmany(x, y) (((x) + ((y) - 1)) / (y))
#define trunc_page(x) ((x) & ~(uint64_t)4095)
#define mutex_owned(l) (*(l) == 1)

struct littlefs_mount { int lock; lfs_t lfs; struct lfs_config cfg;
	uint32_t freeblocks, reserved; uint8_t *usedmap; };
struct littlefs_node { struct littlefs_mount *mount; lfs_file_t file;
	uint32_t reserved, chain; uint64_t low, next, pendingsize; bool sequence; };
static int counts;
static int
littlefs_error(lfs_ssize_t e)
{
	return e == LFS_ERR_NOSPC ? ENOSPC : e < 0 ? EIO : 0;
}
#define lfs_fs_traverse(l, f, a) (counts++, lfs_fs_traverse(l, f, a))
"""
test = r"""
#undef lfs_fs_traverse
enum { PAGE = 4096, BLOCK = 4096, BLOCKS = 160, FILES = 5,
	PAGES = 120, LIMIT = PAGES * PAGE, BEHIND = 65536 };
static uint8_t medium[BLOCK * BLOCKS], usedmap[BLOCKS / 8];
static struct littlefs_mount lm;

static int
device_read(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *p,
    lfs_size_t n)
{
	(void)c;
	memcpy(p, medium + b * BLOCK + o, n);
	return 0;
}

static int
device_prog(const struct lfs_config *c, lfs_block_t b, lfs_off_t o,
    const void *p, lfs_size_t n)
{
	(void)c;
	for (lfs_size_t i = 0; i < n; i++)
		assert(medium[b * BLOCK + o + i] == 0xff);
	memcpy(medium + b * BLOCK + o, p, n);
	return 0;
}

static int
device_erase(const struct lfs_config *c, lfs_block_t b)
{
	(void)c;
	if (lm.freeblocks != 0)
		lm.freeblocks--;
	memset(medium + b * BLOCK, 0xff, BLOCK);
	return 0;
}

static int device_sync(const struct lfs_config *c) { (void)c; return 0; }

/* The free blocks, counted without the code under test. */
static int
mark(void *arg, lfs_block_t block)
{
	/* A file that was inline until now gives a number outside the medium. */
	if (block < BLOCKS)
		((uint8_t *)arg)[block] = 1;
	return 0;
}

static uint32_t
really_free(void)
{
	uint8_t used[BLOCKS] = {0};
	uint32_t count = 0;

	assert(lfs_fs_traverse(&lm.lfs, mark, used) == 0);
	for (int i = 0; i < BLOCKS; i++)
		count += !used[i];
	return count;
}

/* A file with its page cache, and the steps of littlefs_vnops.c. */
struct file {
	struct littlefs_node node;
	uint8_t *data;
	uint32_t size;
	bool dirty[PAGES];
};
static struct file files[FILES];
static unsigned reads, mapped, refused, accepted, tight, skipped, daemon_stores;

static int
store(struct file *f, uint32_t page, bool sequence)
{
	const uint32_t at = page * PAGE;
	const uint32_t len = at >= f->size ? 0 : MIN(PAGE, f->size - at);
	int error;

	if (len == 0) {
		f->dirty[page] = false;
		return 0;
	}
	error = littlefs_store_space(&f->node, at, len, sequence);
	if (error)
		return error;
	assert(lfs_file_seek(&lm.lfs, &f->node.file, (lfs_soff_t)at,
	    LFS_SEEK_SET) == (lfs_soff_t)at);
	assert(lfs_file_write(&lm.lfs, &f->node.file, f->data + at, len) ==
	    (lfs_ssize_t)len);
	f->dirty[page] = false;
	return 0;
}

static void
sync_file(struct file *f)
{
	for (uint32_t p = 0; p < PAGES; p++)
		if (f->dirty[p])
			assert(store(f, p, true) == 0);
	if (lfs_file_size(&lm.lfs, &f->node.file) != (lfs_soff_t)f->size)
		assert(lfs_file_truncate(&lm.lfs, &f->node.file, f->size) == 0);
	littlefs_metadata_changed(&lm);
	assert(lfs_file_sync(&lm.lfs, &f->node.file) == 0);
	littlefs_stored(&f->node, f->size, f->size);
	assert(f->node.reserved == 0);
}

static void
change(struct file *f, uint32_t at, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++)
		f->data[at + i] = (uint8_t)rand();
	for (uint32_t p = at / PAGE; p <= (at + len - 1) / PAGE; p++)
		f->dirty[p] = true;
	f->size = MAX(f->size, at + len);
}

static int
write_file(struct file *f, uint32_t at, uint32_t len)
{
	while (len != 0) {
		uint32_t n = MIN(len, BEHIND - at % BEHIND);
		bool alone = false;
		int error = littlefs_reserve(&f->node, at, at + n,
		    MAX(f->size, at + n));

		if (error) {
			assert(error == ENOSPC);
			sync_file(f);
			alone = true;
			n = MIN(n, PAGE - at % PAGE);
			error = littlefs_reserve(&f->node, at, at + n,
			    MAX(f->size, at + n));
			if (error)
				return error;
			tight++;
		}
		change(f, at, n);
		at += n;
		len -= n;
		if (alone) {
			sync_file(f);
			continue;
		}
		if (f->node.reserved != f->node.chain && f->node.sequence &&
		    trunc_page(at) >= f->node.low + BEHIND) {
			for (uint32_t p = (uint32_t)f->node.low / PAGE;
			    p < at / PAGE; p++)
				if (f->dirty[p])
					assert(store(f, p, true) == 0);
			littlefs_stored(&f->node, trunc_page(at), f->size);
		}
	}
	accepted++;
	return 0;
}

static void
check(struct file *f)
{
	static uint8_t back[LIMIT];

	assert(lfs_file_seek(&lm.lfs, &f->node.file, 0, LFS_SEEK_SET) == 0);
	assert(lfs_file_read(&lm.lfs, &f->node.file, back, LIMIT) ==
	    (lfs_ssize_t)f->size);
	assert(memcmp(back, f->data, f->size) == 0);
}

static void
invariants(void)
{
	uint32_t sum = 0;

	for (int i = 0; i < FILES; i++)
		sum += files[i].node.reserved;
	assert(sum == lm.reserved);
	/* The number must never be too high. */
	assert(lm.freeblocks <= really_free());
}

int
main(void)
{
	char name[16];
	int dirs = 0;

	lm.cfg = (struct lfs_config){ .read = device_read, .prog = device_prog,
	    .erase = device_erase, .sync = device_sync, .read_size = 256,
	    .prog_size = 1, .block_size = BLOCK, .block_count = BLOCKS,
	    .block_cycles = 50, .cache_size = 256, .lookahead_size = 32 };
	lm.lock = 1;
	lm.usedmap = usedmap;
	srand(1);
	assert(lfs_format(&lm.lfs, &lm.cfg) == 0);
	assert(lfs_mount(&lm.lfs, &lm.cfg) == 0);
	for (int i = 0; i < FILES; i++) {
		files[i].node.mount = &lm;
		files[i].data = calloc(1, LIMIT);
		assert(files[i].data != NULL);
		snprintf(name, sizeof(name), "f%d", i);
		assert(lfs_file_open(&lm.lfs, &files[i].node.file, name,
		    LFS_O_RDWR | LFS_O_CREAT) == 0);
		assert(lfs_file_sync(&lm.lfs, &files[i].node.file) == 0);
	}
	for (int step = 0; step < 40000; step++) {
		struct file *f = &files[rand() % FILES];
		uint32_t at, len;

		switch (rand() % 13) {
		case 0: case 1: case 2: case 3:	/* append, or leave a hole */
			at = f->size + (rand() % 8 == 0 ? (uint32_t)rand() % 9000 : 0);
			len = 1 + (uint32_t)rand() % (rand() % 4 == 0 ? 90000 : 3000);
			if (at + len <= LIMIT)
				refused += write_file(f, at, len) != 0;
			break;
		case 4:	case 5:			/* change old data */
			if (f->size == 0)
				break;
			at = (uint32_t)rand() % f->size;
			len = 1 + (uint32_t)rand() % (rand() % 3 == 0 ? 90000 : 5000);
			if (at + len <= LIMIT)
				refused += write_file(f, at, len) != 0;
			break;
		case 6: case 7: case 8: {	/* the page daemon, or fadvise */
			uint32_t p = (uint32_t)rand() % PAGES, k;

			for (k = 0; k < PAGES && !f->dirty[p]; k++)
				p = (p + 1) % PAGES;
			if (k == PAGES)
				break;
			if (store(f, p, false) == 0)
				daemon_stores++;
			else
				skipped++;
			break;
		}
		case 9:				/* read pages without the cache */
			for (int k = 0; k < 4 && f->size != 0; k++) {
				uint8_t back[3 * PAGE];
				const uint32_t have = (uint32_t)lfs_file_size(
				    &lm.lfs, &f->node.file);
				const uint32_t p = (uint32_t)rand() %
				    howmany(f->size, PAGE);
				uint32_t n = MIN(sizeof(back),
				    f->size - p * PAGE);

				if (f->dirty[p] || (n > PAGE && f->dirty[p + 1]) ||
				    (n > 2 * PAGE && f->dirty[p + 2]))
					continue;
				/* Behind the stored data there are zeros. */
				n = p * PAGE >= have ? 0 : MIN(n, have - p * PAGE);
				if (n == 0)
					continue;
				assert(littlefs_file_read_at(&lm.lfs, &f->node.file,
				    p * PAGE, back, n) == (lfs_ssize_t)n);
				assert(memcmp(back, f->data + p * PAGE, n) == 0);
				reads++;
			}
			break;
		case 11:
			sync_file(f);
			check(f);
			break;
		case 10:			/* cut */
			if (rand() % 2 != 0) {	/* mmap and msync */
				static uint8_t old[PAGE];
				const uint32_t p = (uint32_t)rand() %
				    (f->size / PAGE + 1);

				at = p * PAGE;
				if (at >= f->size || f->dirty[p])
					break;
				len = MIN(PAGE, f->size - at);
				memcpy(old, f->data + at, len);
				change(f, at, len);
				if (store(f, p, false) == 0) {
					mapped++;
					break;
				}
				memcpy(f->data + at, old, len);
				f->dirty[p] = false;
				break;
			}
			len = (uint32_t)rand() % ((rand() % 2 == 0 ?
			    MIN(f->size, 9000) : f->size) + 1);
			if (len != f->size && f->node.reserved != 0 &&
			    littlefs_in_chain(&f->node))
				sync_file(f);
			f->size -= len;
			if (lfs_file_size(&lm.lfs, &f->node.file) >
			    (lfs_soff_t)f->size)
				assert(lfs_file_truncate(&lm.lfs, &f->node.file,
				    f->size) == 0);
			memset(f->data + f->size, 0, LIMIT - f->size);
			littlefs_stored(&f->node, MIN(f->node.low, f->size),
			    f->size);
			break;
		default:			/* directories take blocks too */
			if (rand() % 8 != 0)
				break;
			if (dirs < 12 && littlefs_metadata_space(&lm) == 0) {
				snprintf(name, sizeof(name), "d%d", dirs++);
				assert(lfs_mkdir(&lm.lfs, name) == 0);
				littlefs_metadata_changed(&lm);
			} else if (dirs > 0) {
				snprintf(name, sizeof(name), "d%d", --dirs);
				assert(lfs_remove(&lm.lfs, name) == 0);
				littlefs_metadata_changed(&lm);
			}
			break;
		}
		invariants();
	}
	printf("refused %u, accepted %u, alone %u, page daemon %u and %u refused\n",
	    refused, accepted, tight, daemon_stores, skipped);
	assert(reads > 1000 && mapped > 100 && refused > 100 && accepted > 1000 && tight > 100 &&
	    skipped > 100 && daemon_stores > 1000);
	for (int i = 0; i < FILES; i++) {
		sync_file(&files[i]);
		check(&files[i]);
		files[i].size = 0;
		sync_file(&files[i]);
	}
	while (dirs > 0) {
		snprintf(name, sizeof(name), "d%d", --dirs);
		assert(lfs_remove(&lm.lfs, name) == 0);
		littlefs_metadata_changed(&lm);
	}
	/* Unsynchronized data after a large stored part counts once. */
	assert(write_file(&files[0], 0, 40 * PAGE) == 0);
	sync_file(&files[0]);
	assert(write_file(&files[0], 40 * PAGE, 17 * PAGE) == 0);
	assert(littlefs_count_free(&lm) == 0);
	assert(lm.freeblocks == really_free() && lm.freeblocks > BLOCKS / 2);
	files[0].size = 0;
	memset(files[0].dirty, 0, sizeof(files[0].dirty));
	sync_file(&files[0]);
	/* The count reads all metadata, so it must be rare while there is space. */
	counts = 0;
	for (uint32_t at = 0; at < LIMIT / 2; at += 100)
		assert(write_file(&files[0], at, 100) == 0);
	assert(counts <= 1);
	sync_file(&files[0]);
	check(&files[0]);
	/* One program can use nearly all space. */
	uint32_t left = really_free(), got = 0;
	for (int i = 1; i < FILES; i++)
		while (files[i].size + 1000 <= LIMIT &&
		    write_file(&files[i], files[i].size, 1000) == 0)
			got += 1000;
	for (int i = 1; i < FILES; i++) {
		sync_file(&files[i]);
		check(&files[i]);
	}
	printf("littlefs space: passed, %u of %u free blocks used\n",
	    got / BLOCK, left);
	assert(got / BLOCK + 20 > left);
	return 0;
}
"""
out = pathlib.Path(args.out_dir)
out.mkdir(parents=True, exist_ok=True)
(out / "t_space.c").write_text(fixture + read_at + source + test)
lfs = args.littlefs_source.resolve()
subprocess.run([args.cc, *args.cc_flag, "-std=c11", "-Wall", "-Wextra", "-O1",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-DLFS_NO_DEBUG", "-DLFS_NO_WARN", "-DLFS_NO_ERROR",
                "-I", str(lfs), str(out / "t_space.c"),
                str(lfs / "lfs_util.c"), "-o", str(out / "t_space")], check=True)
subprocess.run([str(out / "t_space")], check=True)
