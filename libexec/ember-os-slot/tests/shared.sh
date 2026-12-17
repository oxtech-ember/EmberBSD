#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# On NetBSD, run with no argument to build the fixture.
# For a cross build, pass the target fixture executable as the sole argument.
set -eu
if [ "$#" -eq 0 ]; then
	root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
	tmp=$(mktemp -d)
	trap 'rm -rf "$tmp"' EXIT HUP INT TERM
	cc=${CC:-cc}
	eu=$root/common/lib/libemberupdate
	jsmn=${JSMN_SOURCE:-$root/external/bsd/ntp/dist/libjsmn}
	"$cc" -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
	    -DJSMN_PARENT_LINKS -I"$eu" -I"$jsmn" \
	    "$root/libexec/ember-os-slot/tests/shared.c" "$eu/json.c" \
	    "$jsmn/jsmn.c" -Wl,--gc-sections -o "$tmp/shared"
	set -- "$tmp/shared"
fi
[ "$#" -eq 1 ]
"$1" model '{"model":"Test machine"}'
"$1" model '{"model":["Test machine"]}'
"$1" model '{"model":["Other","Test machine"]}'
for profile in '{}' '{"model":""}' '{"model":false}' '{"model":[]}' \
    '{"model":"Test","vendor":"Test machine"}' '{"model":["Other"]}' \
    '{"model":["Test machine",null]}' '{"model":["","Test machine"]}'; do
	rc=0
	"$1" model "$profile" >/dev/null 2>&1 || rc=$?
	if [ "$rc" -ne 1 ]; then
		echo "expected model rejection for $profile, got exit $rc" >&2
		exit 1
	fi
done
"$1" disabled
test "$("$1" primary)" = /data/pkg
test "$("$1" alternate)" = /data/pkg.alt
for scenario in duplicate missing submount lower-submount home source type \
    label symlink writable disk root; do
	rc=0
	"$1" "$scenario" >/dev/null 2>&1 || rc=$?
	if [ "$rc" -ne 1 ]; then
		echo "expected validation error for $scenario, got exit $rc" >&2
		exit 1
	fi
done
