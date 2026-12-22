#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# makefs on a host with a signed 32-bit dev_t, such as macOS, must not
# sign-extend the device number that it writes to an FFSv2 inode.
set -eu
[ "$#" -eq 0 ] || exit 2
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/makefs-rdev.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

# The statement that ffs_build_dinode2() uses for a device node.
awk '/^ffs_build_dinode2\(/ { body = 1 }
body && /dinp->di_rdev =/ { copy = 1 }
copy { print }
copy && /;/ { done = 1; exit }
END { if (!done) exit 1 }' "$src/usr.sbin/makefs/ffs.c" > "$work/rdev.inc"

cat > "$work/test.c" <<'C'
#include <stdint.h>
#include <stdio.h>

static uint64_t
ufs_rw64(uint64_t v, int needswap)
{
	return needswap ? 0 : v;
}

int
main(void)
{
	struct { uint64_t di_rdev; } out, *dinp = &out;
	/* The host dev_t of macOS. */
	struct { struct { int32_t st_rdev; } st; } ino;
	struct { __typeof__(ino) *inode; } node = { &ino }, *cur = &node;
	struct { int needswap; } opts = { 0 }, *fsopts = &opts;

	/* /dev/dtyU0: major 66, minor 0x80000. */
	ino.st.st_rdev = (int32_t)0x80004200u;
#include "rdev.inc"
	if (dinp->di_rdev != UINT64_C(0x80004200)) {
		fprintf(stderr, "di_rdev is 0x%llx\n",
		    (unsigned long long)dinp->di_rdev);
		return 1;
	}
	puts("makefs device numbers: passed");
	return 0;
}
C
# CFLAGS is an intentional compiler argument list.
${CC:-cc} -Wall -Werror ${CFLAGS:-} -I"$work" "$work/test.c" -o "$work/test"
"$work/test"
