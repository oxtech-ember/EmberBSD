#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run the PCI routing code with a small bridge topology.
set -eu
src=${1:?set the source root}
work=$(mktemp -d "${TMPDIR:-/tmp}/pci-routing.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc=${HOST_CC:-${CC:?set CC to the SDK host compiler}}
awk '/^md_pci_msi_parent\(/ { print "static bool"; copy = 1 }
     /^md_pci_msi_requester_id\(/ { print "uint32_t"; copy = 1 }
     /^pcihost_intr_cells\(/ { print "static u_int"; copy = 1 }
     /^pcihost_intr_map\(/ { print "static int"; copy = 1 }
     /^pcihost_find_intr\(/ { print "static const u_int *"; copy = 1 }
     /^acpi_pci_md_intr_route\(/ { print "static struct acpi_pci_prt *"; copy = 1 }
     copy { print }
     /^}/ { copy = 0 }' "$src/sys/arch/arm/pci/pci_msi_machdep.c" \
    "$src/sys/arch/arm/acpi/acpi_pci_machdep.c" \
    "$src/sys/dev/fdt/pcihost_fdt.c" > "$work/routes.h"
"$cc" ${HOST_CFLAGS:-} -std=c11 -Wall -Wextra -Werror -I"$work" \
    "$src/ember/tests/pci-interrupt-routing.c" -o "$work/check"
"$work/check"
