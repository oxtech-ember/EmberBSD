#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run on NetBSD.  It writes only below /tmp.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${CC:-cc}
eu=$root/common/lib/libemberupdate
jsmn=${JSMN_SOURCE:-$root/external/bsd/ntp/dist/libjsmn}
"$cc" -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -DJSMN_PARENT_LINKS -I"$eu" -I"$jsmn" \
    "$root/libexec/ember-os-slot/tests/booted.c" "$eu/json.c" \
    "$jsmn/jsmn.c" -Wl,--gc-sections -o "$tmp/booted"
"$tmp/booted"
