#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Check the release foundation with the nbmake wrapper of an SDK build.
set -eu

: "${NBMAKE:?set NBMAKE to the SDK nbmake wrapper}"
: "${OS_SOURCE:?set OS_SOURCE to the matching source root}"
work=$(mktemp -d "${TMPDIR:-/tmp}/release-continuation.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
dest="$work/dest"
mkdir -p "$dest/usr/include/sys" "$dest/usr/lib"
for file in METALOG usr/include/sys/types.h usr/lib/libc.a usr/lib/libc.so
do
    : > "$dest/$file"
done

query() {
    "$NBMAKE" -C "$OS_SOURCE" -f "${MAKEFILE:-$OS_SOURCE/Makefile}" -j2 \
        DESTDIR="$dest" MKUPDATE=yes MKUNPRIVED=yes "$@" -V BUILDTARGETS
}
reject() {
    if query "$@" > "$work/invalid" 2>&1; then
        echo 'accepted an incomplete library foundation' >&2
        exit 1
    fi
    grep -Eq 'distribution continuation|must match a separate DESTDIR' "$work/invalid"
}

gate="EMBER_RELEASE_CONTINUE_DESTDIR=$dest"
normal=$(query)
reject "$gate"
: > "$work/.ember-libs-ready"
continued=$(query "$gate")
expected=
for name in $normal; do
    case "$name" in
    do-top-obj|do-tools-obj|do-tools|obj|includes|do-lib) continue ;;
    esac
    expected="$expected $name"
done
test "$normal" != "$continued"
set -- $continued
test "$*" = "${expected# }"
reject "$gate" MKUPDATE=no
reject "$gate" MKUNPRIVED=no
reject "EMBER_RELEASE_CONTINUE_DESTDIR=$work/other"
rm "$dest/usr/lib/libc.a"
reject "$gate"
echo 'PASS: the distribution uses the complete foundation and retains the remaining targets'

# Use real libc prerequisites with small recipes for all four object variants.
# Two development revisions must share objects. Check both mode changes.
work=$(cd "$work" && pwd -P)
cat > "$work/libc.mk" <<'MK'
.OBJDIR: ${TESTDIR}
.if ${.OBJDIR} != ${TESTDIR}
.error Invalid object directory
.endif
MKREPRO_TIMESTAMP= 946684800
.export MKREPRO_TIMESTAMP
LIBCDIR= ${NETBSDSRCDIR}/lib/libc
.include "${NETBSDSRCDIR}/lib/libc/Makefile.inc"
.include "${LIBCDIR}/gen/Makefile.inc"
variants= sysctl.o sysctl.pico sysctl.po sysctl.go
all: ${variants}
${variants}:
	@printf '%s\n' ${USER_VERSIONS:Q} > ${.TARGET:T}
	@echo ${.TARGET} >> compiled
MK
check_versions() {
    : > "$work/compiled"
    "$NBMAKE" -C "$work" -f "$work/libc.mk" -j4 \
        TESTDIR="$work" EMBER_PREVIOUS_SETS="$1" all
    for file in sysctl.o sysctl.pico sysctl.po sysctl.go; do
        cmp "$work/sysctl-versions" "$work/$file"
    done
    test "$(wc -l < "$work/compiled")" -eq "$2"
}
check_versions "$work/first" 4
check_versions "$work/second" 0
check_versions "" 4
grep -q "2000-01-01 00:00:00" "$work/sysctl-versions"
check_versions "$work/first" 4
echo 'PASS: libc variants share the development clock and follow release changes'
