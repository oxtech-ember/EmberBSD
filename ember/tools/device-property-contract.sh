#!/bin/sh
# Origin: EmberBSD - each device property that the kernel reads has a writer.
# SPDX-License-Identifier: BSD-2-Clause
#
# A driver that reads a property which nothing writes fails without a build
# error: it does not attach, or it loses a setting.  An import of new base
# sources can rename or drop a writer.  The list of keys that have no writer
# for a known reason is in device-property-contract.allow.
#
# Only literal keys count.  A read counts when its dictionary is
# device_properties(), directly or through a variable of the same file.
set -eu
src=$(CDPATH= cd -- "${1:-$(dirname -- "$0")/../..}" && pwd)
allow=$src/ember/tools/device-property-contract.allow
tmp=$(mktemp -d "${TMPDIR:-/tmp}/device-property.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

(cd "$src" && find -H sys -type f -name '*.[ch]' -exec \
    grep -l -e prop_dictionary_get -e prop_dictionary_set \
    -e device_setprop {} + | sort) > "$tmp/files"
[ -s "$tmp/files" ] || { echo 'no kernel sources found' >&2; exit 1; }

# One record per C statement: a call can span lines.
(cd "$src" && xargs awk '
BEGIN {
	RS = ";"
	S = "[ \t\n]*"
	KEY = "\"[^\"]*\""
}
function key(text,	n) {
	n = match(text, KEY "$")
	return substr(text, n + 1, length(text) - n - 1)
}
{
	s = $0
	while (match(s, "[A-Za-z_][A-Za-z0-9_]*" S "=" S "device_properties" S "\\(")) {
		v = substr(s, RSTART, RLENGTH)
		s = substr(s, RSTART + RLENGTH)
		sub("[^A-Za-z0-9_].*", "", v)
		dictionary[FILENAME, v] = 1
	}
	s = $0
	while (match(s, "(prop_dictionary_set[a-z0-9_]*|device_setprop[a-z0-9_]*)" S "\\([^,\"]*," S KEY)) {
		print "set", key(substr(s, RSTART, RLENGTH)), FILENAME
		s = substr(s, RSTART + RLENGTH)
	}
	s = $0
	while (match(s, "prop_dictionary_get[a-z0-9_]*" S "\\(" S)) {
		s = substr(s, RSTART + RLENGTH)
		if (match(s, "^device_properties" S "\\([^()]*(\\([^()]*\\))?[^()]*\\)" S "," S KEY)) {
			print "get", key(substr(s, 1, RLENGTH)), FILENAME
		} else if (match(s, "^[A-Za-z_][A-Za-z0-9_]*" S "," S KEY)) {
			m = substr(s, 1, RLENGTH)
			v = m
			sub("[^A-Za-z0-9_].*", "", v)
			if ((FILENAME, v) in dictionary)
				print "get", key(m), FILENAME
		}
	}
}' < "$tmp/files") > "$tmp/uses"

awk -v allow="$allow" '
BEGIN {
	while ((r = (getline line < allow)) > 0) {
		if (line ~ /^#/ || line ~ /^[ \t]*$/)
			continue
		n = split(line, f, " ")
		if (n < 2) {
			printf "allow list: no reason for %s\n", f[1]
			bad = 1
		}
		allowed[f[1]] = 1
	}
	if (r < 0) {
		printf "cannot read %s\n", allow
		bad = 1
	}
}
$1 == "set" { written[$2] = 1; next }
$1 == "get" {
	gets++
	if (index(reads[$2] " ", " " $3 " ") == 0)
		reads[$2] = reads[$2] " " $3
}
END {
	if (!gets) {
		print "found no property read"
		bad = 1
	}
	for (k in reads)
		if (!(k in written) && !(k in allowed)) {
			printf "nothing writes property \"%s\", read by:%s\n",
			    k, reads[k]
			bad = 1
		}
	for (k in allowed)
		if ((k in written) || !(k in reads)) {
			printf "allow list: \"%s\" is %s; remove it\n", k,
			    (k in written) ? "written now" : "not read"
			bad = 1
		}
	exit bad
}' "$tmp/uses"
echo 'PASS: each device property that the kernel reads has a writer'
