#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Pass the program built from kernel.c and ../kernel.c.  Run as root on
# EmberBSD: a rejected kernel must not keep its file system mounted.
set -eu
tool=$(realpath "$1")
test "$(id -u)" -eq 0
work=$(mktemp -d)
cleanup()
{
	if mount | grep -q " on $work/mnt "; then umount -f "$work/mnt" || exit 1; fi
	rm -rf "${work:?}"
}
trap cleanup EXIT
mkdir "$work/mnt"
commit=0123456789012345678901234567890123456789

check()
{
	name=$1 reason=$2
	rc=0
	"$tool" "$work/mnt" "$name" $commit 2>"$work/err" || rc=$?
	test "$rc" = 1
	grep -q "$reason: $work/mnt/$name" "$work/err"
	if grep -q 'cannot unmount' "$work/err"; then
		cat "$work/err" >&2
		exit 1
	fi
	test "$(mount | grep -c " on $work/mnt ")" -eq 0
}

fresh()
{
	mount -t tmpfs tmpfs "$work/mnt"
}

fresh
dd if=/dev/urandom of="$work/mnt/netbsd" bs=64k count=4 2>/dev/null
check netbsd 'unexpected kernel format'
fresh
echo short >"$work/mnt/netbsd"
check netbsd 'unexpected kernel format'
fresh
cp /bin/ls "$work/mnt/netbsd"
check netbsd 'unexpected kernel or OS build'
# An accepted kernel also leaves the file system free.
fresh
cp /bin/ls "$work/mnt/netbsd"
printf '(TEST)\0EmberBSD:%s\0' $commit >>"$work/mnt/netbsd"
"$tool" "$work/mnt" netbsd $commit 2>"$work/err"
test ! -s "$work/err"
test "$(mount | grep -c " on $work/mnt ")" -eq 0
echo 'PASS: a checked kernel does not keep its file system mounted'

# The revision of a kernel is the one that kern.buildinfo will show.
revision()
{
	got=$("$tool" revision "$work" kernel)
	test "$got" = "$1" || { echo "revision: wanted '$1', got '$got'" >&2; exit 1; }
}

printf 'EmberBSD:%s\n\0' $commit >"$work/kernel"
revision $commit
printf 'x\0EmberBSD:%s-modified\0' $commit >"$work/kernel"
revision $commit-modified
# A message that only starts like a build ID is not one.
printf 'EmberBSD:%%s\0EmberBSD:abc\0EmberBSD:%s\0' $commit >"$work/kernel"
revision $commit
printf 'EmberBSD:%sZ\0' $commit >"$work/kernel"
revision ''
printf 'no build ID\0' >"$work/kernel"
revision ''
echo 'PASS: the revision of a kernel file'
