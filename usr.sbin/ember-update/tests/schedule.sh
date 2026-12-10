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
"$cc" -Wall -Wextra -Werror $inc -I"$jsmn" -Deu_save=unused_save -c usr.sbin/ember-update/local.c -o "$tmp/local.o"
"$cc" -Wall -Wextra -Werror $inc -I"$jsmn" common/lib/libemberupdate/json.c "$jsmn/jsmn.c" \
    usr.sbin/ember-update/catalog.c usr.sbin/ember-update/schedule.c usr.sbin/ember-update/tests/schedule.c \
    "$tmp/local.o" -o "$tmp/schedule"
"$tmp/schedule"
