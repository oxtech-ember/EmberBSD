#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run as root on a disposable guest. Pass a writable FFS scratch directory.
# A kernel with the regression can block other mounts of the same file system.
set -eu
PATH=/sbin:/usr/sbin:/bin:/usr/bin
export PATH

cd "${1:?usage: union-rename.sh FFS-directory}"
scratch=$(mktemp -d "$PWD/union-rename.XXXXXXXX")
view=$scratch/view
aliasdir=$scratch/alias
layers=0
alias_mounted=no

unmount_layers()
{
	if [ "$alias_mounted" = yes ]; then
		umount "$aliasdir" || return 1
		alias_mounted=no
	fi
	while [ "$layers" -gt 0 ]; do
		umount "$view" || return 1
		layers=$((layers - 1))
	done
}
trap 'unmount_layers && rm -rf "$scratch"' EXIT

mkdir "$scratch/lower" "$scratch/upper" "$scratch/other" "$view" "$aliasdir"
echo original > "$scratch/lower/target"
mount_null -o ro "$scratch/lower" "$view"
layers=1
mount_union "$scratch/upper" "$view"
layers=2
mount_null "$scratch/other" "$aliasdir"
alias_mounted=yes

# Replace a target that exists only in the lower layer, then an upper target.
echo first > "$view/new"
mv -f "$view/new" "$view/target"
test "$(cat "$view/target")" = first
echo second > "$view/new"
mv -f "$view/new" "$view/target"
test "$(cat "$view/target")" = second

# Suspending the backing mount must wait only for live transactions.
echo "Unmount the sibling null mount"
unmount_layers
test "$(cat "$scratch/lower/target")" = original
test "$(cat "$scratch/upper/target")" = second
echo "PASS: union rename and unmount"
