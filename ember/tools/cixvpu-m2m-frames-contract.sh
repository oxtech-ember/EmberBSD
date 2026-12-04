#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cix-m2m-frames.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp/sys" "$tmp/dev"
ln -s "$src/sys/dev/ic" "$tmp/dev/ic"
ln -s "$src/sys/sys/videoio.h" "$tmp/sys/videoio.h"
ln -s "$src/sys/sys/ioccom.h" "$tmp/sys/ioccom.h"
# Only the kernel-facing DMA type names differ in this userspace unit.
sed '/^#include /d' "$src/sys/dev/ic/cixvpu_frame_pump.h" > "$tmp/pump.h"
sed '/^#include /d' "$src/sys/dev/ic/cixvpu_m2m_frames.h" > "$tmp/frames.h"
sed '/^#include /d' "$src/sys/dev/ic/cixvpu_m2m_frames.c" > "$tmp/frames.c"
"${CC:-cc}" -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror ${CFLAGS:-} \
    -include "$src/ember/tools/cixvpu-m2m-test-abi.h" -I"$tmp" -I"$src/sys/dev/ic" \
    "$src/ember/tools/cixvpu-m2m-frames-contract.c" "$src/sys/dev/ic/cixvpu_m2m_format.c" "$src/sys/dev/ic/cixvpu_hevc_headers.c" \
    -o "${CIXVPU_FRAMES_TEST_OUTPUT:-$tmp/test}"
${TEST_RUNNER:-} "${CIXVPU_FRAMES_TEST_OUTPUT:-$tmp/test}"
