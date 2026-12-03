#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Native EmberBSD videoio.h is part of the tested ABI.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)}
work=$(mktemp -d "${TMPDIR:-/tmp}/cixvpu-m2m-format.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/sys"
ln -s "$src/sys/sys/videoio.h" "$work/sys/videoio.h"
ln -s "$src/sys/sys/ioccom.h" "$work/sys/ioccom.h"
"${CC:-cc}" -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror ${CFLAGS:-} \
    -include "$src/ember/tools/cixvpu-m2m-test-abi.h" \
    -I"$work" -I"$src/sys/dev/ic" "$src/ember/tools/cixvpu-m2m-format-contract.c" \
    "$src/sys/dev/ic/cixvpu_m2m_format.c" -o "$work/contract"
if [ "${CIXVPU_COMPILE_ONLY:-0}" = 1 ]; then
    cp "$work/contract" "${CIXVPU_M2M_FORMAT_OUTPUT:?missing target ELF output path}"
else
    "$work/contract"
fi
