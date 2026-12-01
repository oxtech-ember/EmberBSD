#!/bin/sh
# Host contract for the drm2 Linux compatibility headers that need only
# <linux/types.h>. The kernel-side run is sys/modules/drmkms_linux_test.
# usage: drm2-linux-compat.sh [CC]   (default: $CC, then clang, then cc)
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
root=$(CDPATH= cd -- "$here/../.." && pwd -P)
cc=${1:-${CC:-$(command -v clang || command -v cc)}}
work=$(mktemp -d "${TMPDIR:-/tmp}/drm2-linux-compat.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags="-std=gnu11 -Wall -Wextra -Wno-unused-parameter -Werror -DDRM2_COMPAT_HOST"
# The checkout path can contain spaces: the include paths are separate arguments.
build() {
    out=$1
    shift
    # shellcheck disable=SC2086
    $cc $flags "$@" -I"$here/drm2-linux-compat-shim" \
        -I"$root/sys/external/bsd/drm2/include" -I"$root/sys/external/bsd/drm2/linux" \
        -o "$out" "$here/drm2-linux-compat.c" -lm
}
build "$work/ok"
"$work/ok"
# Negative control: a failing check must fail the runner.
build "$work/bad" -DDRM2_COMPAT_SELFTEST_FAIL
if "$work/bad" >"$work/bad.log" 2>&1; then
    echo 'negative control unexpectedly passed' >&2
    exit 1
fi
grep -q 'FAIL' "$work/bad.log" || { cat "$work/bad.log" >&2; exit 1; }
echo 'drm2-linux-compat host contract: PASS'
