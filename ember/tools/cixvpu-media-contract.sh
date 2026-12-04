#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cixvpu-media.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp/sys" "$tmp/dev"
ln -s "$src/sys/dev/ic" "$tmp/dev/ic"
ln -s "$src/sys/sys/videoio.h" "$tmp/sys/videoio.h"
ln -s "$src/sys/sys/ioccom.h" "$tmp/sys/ioccom.h"
for unit in cixvpu_frame_pump.h cixvpu_m2m_frames.h; do
    sed '/^#include /d' "$src/sys/dev/ic/$unit" > "$tmp/$unit"
done
for unit in cixvpu_acpi_engine.h cixvpu_acpi_media.h cixvpu_acpi_media.c; do
    sed '/^#include /d' "$src/sys/dev/acpi/$unit" > "$tmp/$unit"
done
"${CC:-cc}" -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror -Wno-unused-parameter ${CFLAGS:-} \
    -include "$src/ember/tools/cixvpu-m2m-test-abi.h" -I"$tmp" -I"$src/sys/dev/ic" \
    "$src/ember/tools/cixvpu-media-contract.c" "$src/sys/dev/ic/cixvpu_fw.c" \
    "$src/sys/dev/ic/cixvpu_fw_plan.c" "$src/sys/dev/ic/cixvpu_mmu.c" -o "${CIXVPU_MEDIA_TEST_OUTPUT:-$tmp/test}"
${TEST_RUNNER:-} "${CIXVPU_MEDIA_TEST_OUTPUT:-$tmp/test}"
