#!/bin/sh
# Run the x86 console framebuffer owner functions against a PCI model.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/x86-fb-owner.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
input=${1:-$src/sys/arch/x86/pci/pci_machdep.c}
awk '/BEGIN FRAMEBUFFER OWNER CONTRACT/ { copy = 1; next }
/END FRAMEBUFFER OWNER CONTRACT/ { copy = 0 }
copy { print }' "$input" > "$work/x86-fb-owner.h"
test -s "$work/x86-fb-owner.h"
${CC:-cc} ${CFLAGS:-} -std=c99 -Wall -Wextra -Werror -I"$work" \
    "$src/ember/tools/x86-fb-owner-contract.c" ${LDFLAGS:-} -o "$work/check"
"$work/check"
