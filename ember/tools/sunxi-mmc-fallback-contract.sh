#!/bin/sh
# Origin: EmberBSD; the Allwinner MMC bus clock limit after a data error.
# SPDX-License-Identifier: BSD-2-Clause
set -eu
if [ -z "${CC:-}" ]; then
	printf '%s\n' 'CC must name the selected SDK host compiler' >&2
	exit 2
fi
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=${MMC_SOURCE_ROOT:-$(CDPATH= cd -- "$tools/../.." && pwd)}
work=$(mktemp -d "${TMPDIR:-/tmp}/sunxi-mmc.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
driver="$src/sys/arch/arm/sunxi/sunxi_mmc.c"
{
	grep '^#define[[:space:]]*SUNXI_MMC_SAFE_KHZ' "$driver"
	for name in sunxi_mmc_bus_clock sunxi_mmc_fall_back; do
		printf 'static %s\n' "$([ $name = sunxi_mmc_bus_clock ] &&
		    echo int || echo void)"
		sed -n "/^$name(/,/^}/p" "$driver"
	done
} > "$work/driver.h"
grep -q '^sunxi_mmc_fall_back(' "$work/driver.h"
"$CC" -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -I"$work" \
    -I"$src/sys/arch" "$tools/sunxi-mmc-fallback-contract.c" -o "$work/test"
"$work/test"
