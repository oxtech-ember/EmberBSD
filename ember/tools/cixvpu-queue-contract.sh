#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)}
work=$(mktemp -d "${TMPDIR:-/tmp}/cixvpu-queue.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$src/sys/dev/ic" "$src/ember/tools/cixvpu-queue-contract.c" \
    "$src/sys/dev/ic/cixvpu_queue.c" -o "$work/contract"
"$work/contract"
