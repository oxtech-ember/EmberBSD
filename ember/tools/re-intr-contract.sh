#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
# Exercise the compiled interrupt setup fragment from if_re_pci.c.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
: "${CC:?Set CC to the native clang executable from the SDK prefix}"
source_file=${1:-"$here/../../sys/dev/pci/if_re_pci.c"}
work=$(mktemp -d "${TMPDIR:-/tmp}/re-intr-contract.XXXXXXXX")
trap 'rm -rf "$work"' 0
trap 'exit 1' HUP INT TERM

awk '
    /^re_pci_attach\(/ { attach = 1 }
    attach && /^[[:space:]]+if \(pci_intr_alloc\(/ { copy = 1; start++ }
    copy { print }
    copy && /^[[:space:]]+re_attach\(sc\);/ { complete++; copy = 0 }
    /^}/ { attach = 0 }
    END { exit !(start == 1 && complete == 1) }
' "$source_file" >"$work/fragment.h"
"$CC" -std=c11 -Wall -Wextra -Werror -I"$work" \
    "$here/re-intr-contract.c" -o "$work/contract"
"$work/contract"
