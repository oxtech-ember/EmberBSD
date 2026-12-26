#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Execute the production PCI link IRQ router with mixed ACPI IRQ resources.
set -eu
src=${1:?set the source root}
source_file=$src/sys/dev/acpi/acpi_pci_link.c
work=$(mktemp -d "${TMPDIR:-/tmp}/acpi-pci-link-irq.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc=${HOST_CC:-${CC:?set CC to the SDK host compiler}}

awk '
/^acpi_pci_link_route_irqs\(/ { print "static ACPI_STATUS"; copy = 1 }
copy { print }
copy && /^}/ { copy = 0 }
' "$source_file" > "$work/acpi-pci-link-route.h"
test -s "$work/acpi-pci-link-route.h"

"$cc" ${CPPFLAGS:-} ${HOST_CFLAGS:-${CFLAGS:-}} \
    -std=c11 -Wall -Wextra -Werror \
    -isystem "$src/sys/external/bsd/acpica/dist/include" -I"$work" \
    "$src/ember/tests/acpi-pci-link-irq-contract.c" -o "$work/contract"
"$work/contract"
