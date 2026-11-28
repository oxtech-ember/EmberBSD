#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Check the shared hostap FT functions with a host compiler.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
wpa=${EMBER_WPA_SOURCE:-$src/external/bsd/wpa/dist}/src
work=$(mktemp -d "${TEST_OBJDIR:-${TMPDIR:-/tmp}}/aicwf-ft.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

# Keep only the FT functions and their SHA-256 dependencies at link time.
case $(${CC:-cc} -dumpmachine) in
*darwin*) gc=-Wl,-dead_strip ;;
*)        gc=-Wl,--gc-sections ;;
esac
${CC:-cc} -std=gnu11 -O2 -ffunction-sections -fdata-sections \
    -DCONFIG_IEEE80211R -DCONFIG_NO_STDOUT_DEBUG \
    -I"$wpa" -I"$wpa/utils" ${AICWF_FT_CFLAGS:-} \
    "$src/ember/tools/aicwf-ft.c" "$wpa/common/wpa_common.c" \
    "$wpa/crypto/sha256-prf.c" "$wpa/crypto/sha256.c" \
    "$wpa/crypto/sha256-internal.c" "$wpa/utils/common.c" "$gc" -o "$work/ft"
if [ -n "${TEST_RUNNER:-}" ]; then
    ${TEST_RUNNER} "$work/ft"
else
    "$work/ft"
fi
