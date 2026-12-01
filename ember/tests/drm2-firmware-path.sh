#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Own implementation.  Sources read: drm618/include/drm618_fwpath.h; the GPL original was not read.
# Host contract for the name of a firmware image below the firmware directories of the 6.18 layer (drm618_fwpath.c).
# usage: drm2-firmware-path.sh [CC]   (default: $CC, then clang, then cc)
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
root=$(CDPATH= cd -- "$here/../.." && pwd -P)
d=$root/sys/external/bsd/drm2/drm618
cc=${1:-${CC:-$(command -v clang || command -v cc)}}
work=$(mktemp -d "${TMPDIR:-/tmp}/drm2-firmware-path.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags="-std=gnu11 -O1 -g -Wall -Wextra -Werror"
# shellcheck disable=SC2086
$cc ${CFLAGS:-} $flags -I"$d/include" "$here/drm2-firmware-path.c" "$d/drm618_fwpath.c" ${LDFLAGS:-} -o "$work/ok"
"$work/ok"
# Negative control: a failing check must fail the runner.
# shellcheck disable=SC2086
$cc ${CFLAGS:-} $flags -DFWPATH_SELFTEST_FAIL -I"$d/include" "$here/drm2-firmware-path.c" "$d/drm618_fwpath.c" ${LDFLAGS:-} -o "$work/bad"
if "$work/bad" >"$work/bad.log" 2>&1; then
    echo 'negative control unexpectedly passed' >&2
    exit 1
fi
grep -q 'FAIL' "$work/bad.log" || { cat "$work/bad.log" >&2; exit 1; }
echo 'drm2-firmware-path host contract: PASS'
