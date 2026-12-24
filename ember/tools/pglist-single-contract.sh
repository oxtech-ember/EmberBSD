#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted host regression of the kernel functions.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/pglist-single.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
pglist=$src/sys/uvm/uvm_pglist.c
{
    sed -n '/^#define[[:space:]]*PGLIST_FREE_REJECTS/p' "$pglist"
    sed -n -e '/^#define[[:space:]]*PGLIST_SMALL_PAGES/p' \
        -e '/^#define[[:space:]]*PGLIST_SEARCH_SECONDS/p' \
        -e '/^#define[[:space:]]*PGLIST_STALL_SECONDS/p' \
        -e '/^#define[[:space:]]*PGLIST_PAUSE_MS/p' \
        -e '/^#define[[:space:]]*PGLIST_SCAN_MS/p' "$pglist"
    printf 'static int\n'
    sed -n '/^uvm_pglist_floor(/,/^}/p' "$pglist"
    printf 'static bool\n'
    sed -n '/^uvm_pglist_overdue(/,/^}/p' "$pglist"
    printf 'static void\n'
    sed -n '/^uvm_pglist_wait(/,/^}/p' "$pglist"
    if grep -q '^uvm_pglistalloc_s_free(' "$pglist"; then
        printf 'static bool\n'
        sed -n '/^uvm_pglistalloc_s_free(/,/^}/p' "$pglist"
    fi
    printf 'static int\n'
    sed -n '/^uvm_pglistalloc_s_ps(/,/^}/p' "$pglist"
    printf 'static int\n'
    sed -n '/^uvm_pglistalloc_simple(/,/^}/p' "$pglist"
} > "$work/functions.h"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror ${PGLIST_TEST_CFLAGS:-} \
    -I"$work" "$src/ember/tools/pglist-single-contract.c" -o "$work/check"
"$work/check"
