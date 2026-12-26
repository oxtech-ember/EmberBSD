#!/bin/sh

# Test vmstat against a kernel that exports vm.contig.stats.
set -eu

out=$(mktemp -t vm-contig-stats)
trap 'rm -f "$out"' EXIT HUP INT TERM
vmstat -F >"$out"
awk '
/^free runs by length in pages/ { runs = 1; next }
/^contiguous allocation requests by size/ { table = 1; next }
table && $1 == "size" { header = 1; next }
header && NF {
	rows++
	if (NF != 9 || $2 != $3 + $4 + $5 || $6 > $5 ||
	    $7 > $2 || $9 > $8)
		bad = 1
}
END { exit !(runs && table && header && rows && !bad) }
' "$out"
