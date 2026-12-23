#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare the additions in littlefs_core.c with the upstream functions."""

import argparse
import pathlib
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--cc", required=True)
parser.add_argument("--cc-flag", action="append", default=[])
parser.add_argument("--littlefs-source", required=True)
parser.add_argument("--out-dir", required=True)
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parents[4]
out = pathlib.Path(args.out_dir)
inc = out / "include"
for name, text in {
    "sys/systm.h": """#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define KASSERT(e) assert(e)
uint32_t crc32(uint32_t, const uint8_t *, size_t);
""",
    "machine/endian.h": "#include <stdint.h>\n#include <endian.h>\n",
    "lib/libkern/libkern.h": "#include <sys/systm.h>\n",
}.items():
    path = inc / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)

fixture = r"""
#include <fs/littlefs/littlefs_core.c>
#include <lfs_util.c>
#include <stdio.h>

#define TYPE 0x42
#define FILES 60
#define BLOCKS 256
static uint8_t medium[BLOCKS][4096];
static unsigned long reads;

static int
rd(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *p,
    lfs_size_t n)
{
	(void)c;
	reads += n;
	memcpy(p, medium[b] + o, n);
	return 0;
}

static int
pr(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *p,
    lfs_size_t n)
{
	(void)c;
	for (lfs_size_t i = 0; i < n; i++)
		medium[b][o + i] &= ((const uint8_t *)p)[i];
	return 0;
}

static int
er(const struct lfs_config *c, lfs_block_t b)
{
	(void)c;
	memset(medium[b], 0xff, sizeof(medium[b]));
	return 0;
}

static int
sy(const struct lfs_config *c)
{
	(void)c;
	return 0;
}

static uint8_t readbuf[256], progbuf[256], filebuf[256];
static uint32_t lookbuf[8];
static const struct lfs_config cfg = {
	.read = rd, .prog = pr, .erase = er, .sync = sy,
	.read_size = 256, .prog_size = 16, .block_size = 4096,
	.block_count = BLOCKS, .block_cycles = 500, .cache_size = 256,
	.lookahead_size = sizeof(lookbuf), .read_buffer = readbuf,
	.prog_buffer = progbuf, .lookahead_buffer = lookbuf,
};
static lfs_t lfs;

/* The new function must give the same as the two upstream functions. */
static void
same(const char *path)
{
	struct lfs_info a, b;
	uint8_t x[80], y[80];
	unsigned long two, one;
	lfs_ssize_t want, got;

	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	memset(x, 0, sizeof(x));
	memset(y, 0, sizeof(y));
	lfs_cache_drop(&lfs, &lfs.rcache);
	reads = 0;
	want = lfs_stat(&lfs, path, &a);
	if (want == 0)
		want = lfs_getattr(&lfs, path, TYPE, x, sizeof(x));
	two = reads;
	lfs_cache_drop(&lfs, &lfs.rcache);
	reads = 0;
	got = littlefs_stat_attr(&lfs, path, &b, TYPE, y, sizeof(y));
	one = reads;
	assert(got == want);
	assert(memcmp(x, y, sizeof(x)) == 0);
	if (want >= 0) {
		assert(a.type == b.type && strcmp(a.name, b.name) == 0);
		assert(a.type != LFS_TYPE_REG || a.size == b.size);
		/* The path to the root needs no search. */
		assert(one < two || strcmp(path, "/") == 0);
	}
}

static void
put(const char *path, int seed, size_t size, bool attr)
{
	struct lfs_file_config fc = { .buffer = filebuf };
	uint8_t raw[80], data[600];
	lfs_file_t f;

	memset(raw, seed, sizeof(raw));
	memset(data, seed, sizeof(data));
	assert(lfs_file_opencfg(&lfs, &f, path,
	    LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &fc) == 0);
	assert(lfs_file_write(&lfs, &f, data, size) == (lfs_ssize_t)size);
	assert(lfs_file_close(&lfs, &f) == 0);
	if (attr)
		assert(lfs_setattr(&lfs, path, TYPE, raw, sizeof(raw)) == 0);
}

/* Read a directory; compare each attribute with a search by name. */
static int
walk(const char *path)
{
	struct lfs_info info;
	lfs_dir_t dir;
	char name[300];
	uint8_t x[80], y[80];
	int n = 0;

	assert(lfs_dir_open(&lfs, &dir, path) == 0);
	while (lfs_dir_read(&lfs, &dir, &info) > 0) {
		if (info.name[0] == '.')
			continue;
		snprintf(name, sizeof(name), "%s/%s", path, info.name);
		memset(x, 0, sizeof(x));
		memset(y, 0, sizeof(y));
		assert(lfs_getattr(&lfs, name, TYPE, x, sizeof(x)) ==
		    littlefs_direntry_attr(&lfs, &dir, TYPE, y, sizeof(y)));
		assert(memcmp(x, y, sizeof(x)) == 0);
		n++;
	}
	assert(lfs_dir_close(&lfs, &dir) == 0);
	return n;
}

int
main(void)
{
	char path[64];
	uint8_t raw[80], data[300];

	/* The kernel CRC must agree with the disk format. */
	for (size_t i = 0; i < sizeof(data); i++)
		data[i] = i * 167 + 13;
	for (size_t o = 0; o < 4; o++) {
		for (size_t n = 0; n < sizeof(data) - 4; n++) {
			uint32_t c = 0xffffffff ^ n;
			for (size_t i = 0; i < n; i++) {
				c ^= data[o + i];
				for (int k = 0; k < 8; k++)
					c = c >> 1 ^ (c & 1 ? 0xedb88320 : 0);
			}
			assert(lfs_crc(0xffffffff ^ n, data + o, n) == c);
		}
	}

	assert(lfs_crc(0x12345678, NULL, 0) == 0x12345678);

	memset(medium, 0xff, sizeof(medium));
	assert(lfs_format(&lfs, &cfg) == 0 && lfs_mount(&lfs, &cfg) == 0);
	memset(raw, 7, sizeof(raw));
	assert(lfs_setattr(&lfs, "/", TYPE, raw, sizeof(raw)) == 0);
	assert(lfs_mkdir(&lfs, "/d") == 0);
	assert(lfs_setattr(&lfs, "/d", TYPE, raw, sizeof(raw)) == 0);
	assert(lfs_mkdir(&lfs, "/d/sub") == 0);
	assert(lfs_setattr(&lfs, "/d/sub", TYPE, raw, sizeof(raw)) == 0);
	/* So many files need more than one metadata pair. */
	for (int i = 0; i < FILES; i++) {
		snprintf(path, sizeof(path), "/d/file%02d", i);
		put(path, i + 1, i * 9, true);
	}
	put("/d/noattr", 1, 20, false);
	for (int i = 0; i < FILES; i += 7) {
		snprintf(path, sizeof(path), "/d/file%02d", i);
		assert(lfs_remove(&lfs, path) == 0);
	}
	for (int i = 0; i < FILES; i++) {
		snprintf(path, sizeof(path), "/d/file%02d", i);
		same(path);
	}
	same("/");
	same("/d");
	same("/d/");
	same("/d/sub");
	same("/d/sub/none");
	same("/d/noattr");
	same("/d/file01/");
	same("/d/file01/x");
	assert(walk("/d") == FILES - (FILES + 6) / 7 + 2);
	assert(walk("/d/sub") == 0);
	assert(lfs_unmount(&lfs) == 0);
	puts("littlefs attribute reads passed");
	return 0;
}
"""
cfile, exe = out / "t_stat_attr.c", out / "t_stat_attr"
cfile.write_text(fixture)
subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                "-Wno-unused-function", *args.cc_flag,
                "-I" + str(inc), "-I" + args.littlefs_source,
                "-idirafter", str(root / "sys"), str(cfile),
                str(root / "sys/lib/libkern/crc32.c"), "-o", str(exe)],
               check=True)
subprocess.run([str(exe)], check=True)
