#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# unresolved618.sh [--update] MODULE.kmod KERNEL [PROVIDER...]
#
# The names that the module i915drm618 uses and that nothing defines: the
# undefined names of the module (nm of the partially linked object) minus
# those it defines itself, minus those that the kernel (the ELF file of its
# configuration, GENERIC_ARL_DRM618) and the PROVIDERs (modules of the 6.18
# core: drmkms618, drmkms618_sched, drmkms618_ttm) define.  The list is
# compared with the expected one, drm618/tools/i915drm618-unresolved.txt
# (EXPECTED overrides the path): exit 0 when they are equal, 1 when they
# differ (the difference is printed: "<" a name that is gone, ">" a name that
# is new), 2 for a wrong call.  --update writes the found list as the
# expected one.  The module cannot be loaded until the list is empty.
# NM names the tool (default llvm-nm, else nm).

set -u

here=$(cd "$(dirname "$0")" && pwd)
expected=${EXPECTED:-$here/i915drm618-unresolved.txt}
update=0
if [ "${1:-}" = --update ]; then
	update=1
	shift
fi
if [ $# -lt 2 ]; then
	echo "usage: unresolved618.sh [--update] MODULE.kmod KERNEL [PROVIDER...]" >&2
	exit 2
fi
nm=${NM:-}
if [ -z "$nm" ]; then
	if command -v llvm-nm >/dev/null 2>&1; then nm=llvm-nm; else nm=nm; fi
fi
mod=$1
shift
for f in "$mod" "$@"; do
	if [ ! -f "$f" ]; then
		echo "unresolved618.sh: no such file: $f" >&2
		exit 2
	fi
done

tmp=$(mktemp -d "${TMPDIR:-/tmp}/unres618.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

LC_ALL=C
export LC_ALL
"$nm" -g --undefined-only "$mod" | awk 'NF==2 {print $2}' | sort -u > "$tmp/undef"
"$nm" -g --defined-only "$mod" | awk 'NF==3 {print $3}' | sort -u > "$tmp/own"
: > "$tmp/prov"
for p in "$@"; do
	"$nm" -g --defined-only "$p" | awk 'NF==3 {print $3}' >> "$tmp/prov"
done
sort -u "$tmp/prov" -o "$tmp/prov"
# The edges of a link set (__start_link_set_X, __stop_link_set_X) are made by the module loader (kern/subr_kobj.c), from
# the sections of the module that is being loaded; no module defines them.
comm -23 "$tmp/undef" "$tmp/own" | comm -23 - "$tmp/prov" | grep -v -e '^__start_link_set_' -e '^__stop_link_set_' > "$tmp/found"
nfound=$(wc -l < "$tmp/found" | tr -d ' ')

if [ "$update" = 1 ]; then
	cp "$tmp/found" "$expected"
	echo "unresolved618.sh: $nfound names written to $expected"
	exit 0
fi
if [ ! -f "$expected" ]; then
	echo "unresolved618.sh: no expected list: $expected" >&2
	exit 2
fi
if diff "$expected" "$tmp/found" > "$tmp/diff"; then
	echo "unresolved618.sh: ok, $nfound names unresolved, as expected"
	exit 0
fi
sed -n -e 's/^< /< /p' -e 's/^> /> /p' "$tmp/diff"
echo "unresolved618.sh: FAIL, the unresolved names differ from $expected ($nfound found, $(wc -l < "$expected" | tr -d ' ') expected)" >&2
exit 1
