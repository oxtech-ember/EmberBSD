#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Exercise device tree selection with and without EFI ACPI support.
set -eu
src=${1:?set the source root}
work=$(mktemp -d "${TMPDIR:-/tmp}/efi-fdt.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc=${HOST_CC:-${CC:?set CC to the SDK host compiler}}
awk '/^efi_fdt_select\(/ { print "static int"; copy = 1 }
     copy { print }
     copy && /^}/ { exit }' "$src/sys/stand/efiboot/efifdt.c" > "$work/select.h"
for mode in -UEFIBOOT_ACPI -DEFIBOOT_ACPI; do
    "$cc" ${HOST_CFLAGS:-} "$mode" -std=c11 -Wall -Wextra -Werror -I"$work" \
        "$src/ember/tests/efi-fdt-select.c" -o "$work/check"
    "$work/check"
done
