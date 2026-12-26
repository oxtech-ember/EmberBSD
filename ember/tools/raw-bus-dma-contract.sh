#!/bin/sh
# Origin: EmberBSD; execute extracted raw bus_dma production paths.
# SPDX-License-Identifier: BSD-2-Clause
set -eu
if [ "$#" -ne 1 ]; then
    echo "usage: $0 source-tree" >&2
    exit 2
fi
src=$(CDPATH= cd -- "$1" && pwd)
testdir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/raw-bus-dma.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc=${CC:?set CC to the SDK host compiler}
extract() {
    file=$1
    name=$2
    prefix=$3
    printf '%s\n' "$prefix" >> "$work/production.h"
    awk -v name="$name" '
        $0 ~ "^" name "[(]" { copying=1 }
        copying { print }
        copying && /^}/ { found=1; exit }
        END { if (!found) exit 1 }
    ' "$file" >> "$work/production.h"
}
for arch in arm riscv; do
    : > "$work/production.h"
    if [ "$arch" = arm ]; then
        file=$src/sys/arch/arm/arm32/bus_dma.c
        define=-DTEST_ARM
    else
        file=$src/sys/arch/riscv/riscv/bus_dma.c
        define=-DTEST_RISCV
    fi
    extract "$file" _bus_dma_paddr_inrange 'static inline test_range *'
    extract "$file" _bus_dma_busaddr_to_paddr 'static inline paddr_t'
    extract "$file" _bus_dmamap_load_paddr 'static int'
    # bus_dma(9) gives flags to each load function, and neither of these two
    # ports needs them here. Permit this in this one function only.
    printf '%s\n' '#pragma GCC diagnostic push' \
        '#pragma GCC diagnostic ignored "-Wunused-parameter"' \
        >> "$work/production.h"
    extract "$file" _bus_dmamap_load_raw int
    printf '%s\n' '#pragma GCC diagnostic pop' >> "$work/production.h"
    extract "$file" _bus_dmamap_sync_linear 'static inline void'
    "$cc" ${CPPFLAGS:-} ${CFLAGS:-} -std=gnu11 -Wall -Wextra -Werror \
        "$define" -I"$work" "$testdir/raw-bus-dma-fixture.c" \
        -o "$work/$arch-contract"
    "$work/$arch-contract"
done
