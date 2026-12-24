#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted host regression of the kernel functions.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/dma-memory.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
{
    printf 'static int\n'
    sed -n '/^fdt_dma_translate(/,/^}/p' "$src/sys/dev/fdt/fdtbus.c"
    printf 'static bus_dma_tag_t\n'
    sed -n '/^fdt_get_dma_tag(/,/^}/p' "$src/sys/dev/fdt/fdtbus.c"
    printf 'static bool\n'
    sed -n '/^uvm_pglist_usable(/,/^}/p' "$src/sys/uvm/uvm_pglist.c"
    printf 'static int\n'
    sed -n '/^uvm_pglistalloc_c_ps(/,/^}/p' "$src/sys/uvm/uvm_pglist.c"
    printf 'int\n'
    sed -n '/^uvm_pglistalloc(/,/^}/p' "$src/sys/uvm/uvm_pglist.c"
    printf 'static bus_dma_tag_t\n'
    sed -n '/^fdtbus_dma_tag_create(/,/^}/p' \
        "$src/sys/arch/mips/fdt/fdt_dma_machdep.c" |
        sed 's/^fdtbus_dma_tag_create(/mips_tag_create(/'
} > "$work/functions.h"
# Allow a separate sanitizer run with the same compiler and input.
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror ${DMA_TEST_CFLAGS:-} \
    -I"$work" "$src/ember/tools/dma-memory-contract.c" -o "$work/check"
"$work/check"
