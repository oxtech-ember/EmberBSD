#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Set CC to the selected host C compiler.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cd "$root"
cc=${CC:-cc}
jsmn=${JSMN_DIR:-external/bsd/ntp/dist/libjsmn}
inc="-Icommon/lib/libemberupdate -Iusr.sbin/ember-update -DJSMN_PARENT_LINKS"
inc="$inc -DHOLD=\"$tmp/hold.json\""
"$cc" -Wall -Wextra -Werror $inc -I"$jsmn" -Deu_run=mock_run -Disatty=mock_isatty \
    -c usr.sbin/ember-update/consent.c -o "$tmp/consent.o"
"$cc" -Wall -Wextra -Werror $inc -I"$jsmn" common/lib/libemberupdate/json.c "$jsmn/jsmn.c" \
    usr.sbin/ember-update/catalog.c usr.sbin/ember-update/local.c \
    usr.sbin/ember-update/tests/consent.c "$tmp/consent.o" -o "$tmp/consent"
"$tmp/consent"
echo 'PASS: only consent overwrites the other slot'
