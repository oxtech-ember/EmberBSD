#!/bin/sh
# Origin: EmberBSD; execute the production OF_parent parent index.
# SPDX-License-Identifier: BSD-2-Clause
set -eu
: "${CC:?Select the native SDK compiler}"
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=${FDT_PARENT_SOURCE_ROOT:-$(CDPATH= cd -- "$tools/../.." && pwd)}
work=$(mktemp -d "${TMPDIR:-/tmp}/fdt-parent.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
file="$src/sys/dev/fdt/fdt_openfirm.c"
{
	sed -n '/^#define[[:space:]]*OF_PARENT_NODES/,/^static uint32_t of_parents_size;/p' "$file"
	for name in of_index_parents of_parent_offset OF_parent; do
		grep -q "^$name(" "$file" || continue
		case $name in
		of_index_parents) printf 'static void\n' ;;
		of_parent_offset) printf 'static int\n' ;;
		OF_parent) printf 'int\n' ;;
		esac
		sed -n "/^$name(/,/^}/p" "$file"
	done
} > "$work/parent.h"
"$CC" -std=c99 -Wall -Wextra -Werror ${CPPFLAGS:-} -UNDEBUG -I"$work" \
    "$tools/fdt-parent-contract.c" ${LDFLAGS:-} -lfdt -o "$work/test"
"$work/test"
