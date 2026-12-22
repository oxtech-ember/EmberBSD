#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run the production ucom cancel and close routines with overlapping nodes.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=$here/../../sys/dev/usb/ucom.c
work=$(mktemp -d "${TMPDIR:-/tmp}/ucom-node-close.XXXXXX")
trap 'rm -rf "$work"' EXIT
extract() {
    awk -v name="$1" '
        $0 ~ "^" name "\\(" {print prev; copy=1}
        copy {print}
        copy && /^}/ {exit}
        {prev=$0}
    ' "$src" > "$work/$1.inc"
    test -s "$work/$1.inc"
}
extract ucomcancel
extract ucomclose
${CC:-cc} ${CFLAGS:--O2 -g} -std=gnu11 -Wall -Wextra -Werror \
    -Wno-unused-parameter -UNDEBUG -I "$work" "$here/ucom-node-close.c" \
    -o "$work/check"
"$work/check"
