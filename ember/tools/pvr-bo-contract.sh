#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD production PowerVR BO and native GEM lifetime contract.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
work=$(mktemp -d "${TMPDIR:-/tmp}/pvr-bo.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sed '/^#include /d' "$src/sys/external/bsd/drm2/powervr/pvr_drm.h" \
    > "$work/pvr-uapi-body.h"
sed '/^#include /d' "$src/sys/external/bsd/drm2/powervr/pvr_bo.c" \
    > "$work/pvr-bo-body.h"
sed '/^#include /d' "$src/sys/dev/powervr/pvr_mmu.h" \
    > "$work/pvr-mmu-body.h"
sed '/^#include /d' "$src/sys/arch/arm/sunxi/sun60i_a733_gpu_mmu.h" \
    >> "$work/pvr-mmu-body.h"
printf 'int\n' > "$work/pvr-gem-core-body.h"
sed -n '/^drm_gem_close_ioctl(/,/^}/p' \
    "$src/sys/external/bsd/drm2/dist/drm/drm_gem.c" >> "$work/pvr-gem-core-body.h"
for name in drm_gem_pager_reference drm_gem_pager_detach; do
    printf 'void\n' >> "$work/pvr-gem-core-body.h"
    sed -n "/^$name(/,/^}/p" "$src/sys/external/bsd/drm2/drm/drm_gem_vm.c" \
        >> "$work/pvr-gem-core-body.h"
done
# The page allocator itself, for the walk model.
pglist=$src/sys/uvm/uvm_pglist.c
fn() {
    printf '%s\n' "$1"
    sed -n "/^$2(/,/^}/p" "$pglist"
}
{
    sed -n -e '/^#define[[:space:]]*PGLIST_/p' \
        -e '/^#define[[:space:]]*CONTIG_FREERUN/p' \
        -e '/^#define[[:space:]]*CONTIG_AGGRESSIVE/p' "$pglist"
    fn 'static int' uvm_pglist_floor
    fn 'static bool' uvm_pglist_overdue
    fn 'static void' uvm_pglist_wait
    fn 'static bool' uvm_pglist_usable
    fn 'static int' uvm_pglistalloc_c_ps
    fn 'static bool' uvm_pglistalloc_scan
    fn 'static int' uvm_pglistalloc_contig
    fn 'static int' uvm_pglistalloc_s_ps
    fn 'static bool' uvm_pglistalloc_s_free
    fn 'static int' uvm_pglistalloc_simple
    fn 'static int' uvm_pglistalloc
} > "$work/pvr-bo-walk-functions.h"
for shift in 12 14; do
    # shellcheck disable=SC2086
    "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
        ${CFLAGS:-} -DPAGE_SHIFT="$shift" -I"$work" -I"$src/ember/tools" \
        -c "$src/ember/tools/pvr-bo-walk.c" -o "$work/walk.o"
    # shellcheck disable=SC2086
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
        ${CFLAGS:-} -DPAGE_SHIFT="$shift" -I"$work" \
        "$src/ember/tools/pvr-bo-contract.c" "$work/walk.o" -o "$work/contract"
    "$work/contract"
done
