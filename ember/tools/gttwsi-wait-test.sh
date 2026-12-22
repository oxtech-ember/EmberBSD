#!/bin/sh
# Origin: EmberBSD - run the TWSI step wait on a model controller.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gttwsi-wait.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
# Take the handler and the wait from the driver.
awk '
!body && /^(gttwsi_intr|gttwsi_wait)\(/ {
	name = $0
	sub(/\(.*/, "", name)
	if (prev == "int" || prev == "static int") {
		print prev
		body = 1
		found[name] = 1
	}
}
body { print }
body && /^}$/ { body = 0 }
{ prev = $0 }
END {
	if (!("gttwsi_intr" in found) || !("gttwsi_wait" in found)) {
		print "missing gttwsi_intr or gttwsi_wait" > "/dev/stderr"
		exit 1
	}
}
' "$src/sys/dev/i2c/gttwsi_core.c" > "$tmp/gttwsi-driver.inc"
grep -E '^#define[[:space:]]+(CONTROL_|TWSI_SPIN_POLLS|TWSI_RETRY_DELAY)' \
    "$src/sys/dev/i2c/gttwsireg.h" > "$tmp/gttwsi-reg.inc"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -I"$tmp" \
    "$src/ember/tools/gttwsi-wait-test.c" -o "$tmp/test"
"$tmp/test"
