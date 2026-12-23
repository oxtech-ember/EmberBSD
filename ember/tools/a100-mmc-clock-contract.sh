#!/bin/sh
# Origin: EmberBSD; exercise the production A100/A133 MMC module clocks.
# SPDX-License-Identifier: BSD-2-Clause
set -eu
if [ -z "${CC:-}" ]; then
	printf '%s\n' 'CC must name the selected SDK host compiler' >&2
	exit 2
fi
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=${MMC_CLOCK_SOURCE_ROOT:-$(CDPATH= cd -- "$tools/../.." && pwd)}
work=$(mktemp -d "${TMPDIR:-/tmp}/a100-mmc-clock.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
ccu="$src/sys/arch/arm/sunxi/sun50i_a100_ccu.c"
awk '/^#define[[:space:]]+SUNXI_CCU_NM\(/ {copy=1} \
    copy {print; if ($0 !~ /\\$/) exit}' \
    "$src/sys/arch/arm/sunxi/sunxi_ccu.h" > "$work/nm-macro.h"
grep '^#define[[:space:]]*SUNXI_CCU_NM_' \
    "$src/sys/arch/arm/sunxi/sunxi_ccu.h" >> "$work/nm-macro.h"
{
	grep '^static const char \*mod_parents\[\]' "$ccu"
	awk '/^#define[[:space:]]+A100_MMC\(/ {copy=1} \
	    copy {print; if ($0 !~ /\\$/) exit}' "$ccu"
	printf 'static struct sunxi_ccu_clk mmc_clks[] = {\n'
	grep '^	A100_MMC(' "$ccu" | sed 's/A100_CLK_MMC\([0-9]\)/\1/'
	printf '};\n'
} > "$work/mmc-clks.h"
sed '/^#include /d; /^__KERNEL_RCSID(/d' \
    "$src/sys/arch/arm/sunxi/sunxi_ccu_nm.c" > "$work/ccu-nm.h"
"$CC" -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
    -Wno-absolute-value -I"$work" \
    "$tools/a100-mmc-clock-contract.c" -o "$work/test"
"$work/test"
