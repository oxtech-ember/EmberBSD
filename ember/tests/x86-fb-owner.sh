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
sed -n \
    -e '/^struct btinfo_common {/,/^};/p' \
    -e '/BEGIN GOP PCI OWNER CONTRACT/,/END GOP PCI OWNER CONTRACT/p' \
    "$src/sys/arch/x86/include/bootinfo.h" > "$work/gop-pci-owner.h"
${CC:-cc} ${CFLAGS:-} -std=c99 -Wall -Wextra -Werror -I"$work" \
    "$src/ember/tools/x86-fb-owner-contract.c" ${LDFLAGS:-} -o "$work/check"
"$work/check"
awk '/BEGIN EFI GOP PCI OWNER/ { copy = 1; next }
/END EFI GOP PCI OWNER/ { copy = 0 }
copy { print }' "$src/sys/arch/i386/stand/efiboot/eficons.c" > "$work/efi-gop-owner.h"
${CC:-cc} ${CFLAGS:-} -std=c99 -Wall -Wextra -Werror -I"$work" \
    "$src/ember/tools/efi-gop-pci-owner-contract.c" ${LDFLAGS:-} -o "$work/efi-check"
"$work/efi-check"
