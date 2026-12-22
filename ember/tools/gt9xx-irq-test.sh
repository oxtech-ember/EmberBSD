#!/bin/sh
# Origin: EmberBSD - run the GT9xx interrupt and polling thread on a model.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gt9xx-irq.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
# Take the softc, the tunables and the functions under test from the driver.
awk '
BEGIN {
	n = split("read ack report active wake intr wait_ticks prove service " \
	    "poll start stop suspend resume enable disable detach childdet " \
	    "now_us trace_set",
	    list, " ")
	for (i = 1; i <= n; i++)
		want["gt9xx_" list[i]] = 1
}
/^struct gt9xx_softc \{/ { body = 1 }
/^#define GT9XX_/ { print; next }
!body && /^[a-z0-9_]+\(/ {
	name = $0
	sub(/\(.*/, "", name)
	if (name in want && prev ~ /^static [a-z0-9_]+$/) {
		print prev
		body = 1
		found[name] = 1
	}
}
body { print }
body && /^};?$/ { body = 0 }
{ prev = $0 }
END {
	for (name in want)
		if (!(name in found)) {
			print "missing " name > "/dev/stderr"
			exit 1
		}
}
' "$src/sys/dev/i2c/gt9xx.c" > "$tmp/gt9xx-driver.inc"
${CC:-cc} -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -Wno-unused-parameter -DFDT -I"$tmp" -I"$src/sys/dev/i2c" \
    "$src/ember/tools/gt9xx-irq-test.c" "$src/sys/dev/i2c/gt9xx_frame.c" \
    "$src/sys/dev/i2c/gt9xx_trace.c" \
    -lpthread -o "$tmp/test"
"$tmp/test"
