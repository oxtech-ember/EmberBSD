#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Check the AIC FT element helpers and FT authentication frame checks.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/aicwf-ft-ies.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$src/sys/dev/ic" \
    "$src/ember/tools/aicwf-ft-ies.c" -o "$work/check"
"$work/check"
