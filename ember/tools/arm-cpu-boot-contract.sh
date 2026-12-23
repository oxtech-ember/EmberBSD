#!/bin/sh
# Origin: EmberBSD; execute the production Arm secondary processor wait.
# SPDX-License-Identifier: BSD-2-Clause
set -eu
if [ -z "${CC:-}" ]; then
	printf '%s\n' 'CC must name the selected SDK host compiler' >&2
	exit 2
fi
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=${CPU_BOOT_SOURCE_ROOT:-$(CDPATH= cd -- "$tools/../.." && pwd)}
work=$(mktemp -d "${TMPDIR:-/tmp}/arm-cpu-boot.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
{
	printf 'void\n'
	sed -n '/^cpu_boot_secondary_processors(void)/,/^}/p' \
	    "$src/sys/arch/arm/arm/cpu_subr.c"
} > "$work/cpu-boot.h"
"$CC" -std=c11 -Wall -Wextra -Werror -I"$work" \
    "$tools/arm-cpu-boot-contract.c" -o "$work/test"
"$work/test"
