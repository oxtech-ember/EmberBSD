#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted host regression of the kernel functions.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/pglist-wait.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
pglist=$src/sys/uvm/uvm_pglist.c
fn() {
    printf '%s\n' "$1"
    sed -n "/^$2(/,/^}/p" "$pglist"
}
{
    sed -n -e '/^#define[[:space:]]*PGLIST_SMALL_PAGES/p' \
        -e '/^#define[[:space:]]*PGLIST_SEARCH_SECONDS/p' \
        -e '/^#define[[:space:]]*PGLIST_STALL_SECONDS/p' \
        -e '/^#define[[:space:]]*PGLIST_PAUSE_MS/p' \
        -e '/^#define[[:space:]]*PGLIST_SCAN_MS/p' \
        -e '/^#define[[:space:]]*PGLIST_FREE_REJECTS/p' "$pglist"
    fn 'static int' uvm_pglist_floor
    fn 'static bool' uvm_pglist_overdue
    fn 'static void' uvm_pglist_wait
    fn 'static bool' uvm_pglist_usable
    fn 'static int' uvm_pglistalloc_c_ps
    fn 'static bool' uvm_pglistalloc_scan
    fn 'static int' uvm_pglistalloc_contig_aggressive
    fn 'static int' uvm_pglistalloc_s_ps
    fn 'static bool' uvm_pglistalloc_s_free
    fn 'static int' uvm_pglistalloc_simple
} > "$work/functions.h"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror ${PGLIST_TEST_CFLAGS:-} \
    -I"$work" "$src/ember/tools/pglist-wait-contract.c" -o "$work/check"
"$work/check"
