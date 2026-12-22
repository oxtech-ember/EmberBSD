#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cd "$root"
jsmn=${JSMN_DIR:-external/bsd/ntp/dist/libjsmn}
"${CC:-cc}" -Wall -Wextra -Werror -DJSMN_PARENT_LINKS \
    -Icommon/lib/libemberupdate -Iusr.sbin/ember-update -I"$jsmn" \
    common/lib/libemberupdate/json.c "$jsmn/jsmn.c" usr.sbin/ember-update/local.c \
    usr.sbin/ember-update/tests/handoff-copy.c -o "$tmp/handoff-copy"
"$tmp/handoff-copy"
