#!/bin/sh
# Origin: EmberBSD - test the bus speed choice of the Allwinner TWI driver.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/sunxi-twi-rate.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
# Take the divider and speed functions from the driver.
awk '
!body && /^sunxi_twi_(calc_rate|set_clock|bus_rate)\(/ {
	name = $0
	sub(/\(.*/, "", name)
	if (prev ~ /^static [a-z_]+$/) {
		print prev
		body = 1
		found++
	}
}
body { print }
body && /^}$/ { body = 0 }
{ prev = $0 }
END {
	if (found != 3) {
		print "missing sunxi_twi speed functions" > "/dev/stderr"
		exit 1
	}
}
' "$src/sys/arch/arm/sunxi/sunxi_twi.c" > "$tmp/sunxi-twi-rate.inc"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -I"$tmp" \
    "$src/ember/tools/sunxi-twi-rate-test.c" -o "$tmp/test"
"$tmp/test"
