#!/bin/sh
# Origin: EmberBSD - full-size root slot of the A133 tablet, AI-assisted.
# SPDX-License-Identifier: BSD-2-Clause
#
# a133-full-slot.sh IMAGE OUTPUT SIZE ROOT-LABEL [SWAP-MB]
#
# Makes a file system of SIZE bytes from the root of an a133 image. SIZE is the
# size of the target partition; it is rounded down to a whole file system
# block. ROOT-LABEL is its GPT name, for example ember-root-b. The new root
# names that partition in fstab and holds a swap file of SWAP-MB (default 512).
# Run it as root on EmberBSD. VND selects the free vnd unit (default vnd0).

set -eu
PATH=/sbin:/usr/sbin:/bin:/usr/bin
umask 022

[ $# -ge 4 ] || { echo "usage: $0 image output size root-label [swap-MB]" >&2; exit 2; }
image=$1 output=$2 size=$3 label=$4 swap=${5:-512}
[ -s "$image" ] || { echo "$0: no image $image" >&2; exit 1; }
[ ! -e "$output" ] || { echo "$0: $output exists" >&2; exit 1; }
unit=${VND:-vnd0}
# The letter of the partition that covers the whole disk on this machine.
raw=$(echo abcdefghijklmnop | cut -c $(($(sysctl -n kern.rawpartition) + 1)))

# Sector and length of the root partition of the image.
set -- $(gpt show -l "$image" | awk '/GPT part - UDISK$/ { print $1, $2 }')
[ $# -eq 2 ] || { echo "$0: no UDISK partition in $image" >&2; exit 1; }

bsize=65536
size=$((size / bsize * bsize))

work=$(mktemp -d "${TMPDIR:-/var/tmp}/a133-slot.XXXXXX")
mounted=no configured=no done=no
cleanup() {
	[ "$mounted" = no ] || umount "$work/mnt" || { echo "$0: $work is still mounted" >&2; return; }
	# Detach only the unit that this run configured.
	[ "$configured" = no ] || vndconfig -u "$unit" || :
	[ "$done" = yes ] || rm -f "$output"
	rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir "$work/mnt"

dd if="$image" of="$work/root.ffs" bs=512 skip="$1" count="$2" msgfmt=quiet
vndconfig "$unit" "$work/root.ffs"
configured=yes
mount -o ro "/dev/$unit$raw" "$work/mnt"
mounted=yes
makefs -t ffs -o version=2,bsize=$bsize,fsize=8192,density=16384 -s "$size" \
    "$output" "$work/mnt" >/dev/null
umount "$work/mnt"
mounted=no
vndconfig -u "$unit"
configured=no

vndconfig "$unit" "$output"
configured=yes
mount "/dev/$unit$raw" "$work/mnt"
mounted=yes
sed "s|^NAME=UDISK|NAME=$label|" "$work/mnt/etc/fstab" >"$work/fstab"
grep -q "^NAME=$label[[:space:]]" "$work/fstab"
# A swap file must not have holes.
dd if=/dev/zero of="$work/mnt/var/swapfile" bs=1m count="$swap" msgfmt=quiet
chmod 600 "$work/mnt/var/swapfile"
printf '/var/swapfile\t\tnone\t\tswap\tsw,priority=1\n' >>"$work/fstab"
cat "$work/fstab" >"$work/mnt/etc/fstab"
umount "$work/mnt"
mounted=no
fsck_ffs -n -f "/dev/r$unit$raw" >/dev/null
done=yes
