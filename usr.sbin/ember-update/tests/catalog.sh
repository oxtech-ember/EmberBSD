#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Validate archived CMS envelopes and package indices through the native parser.
set -eu
if [ "$#" -ne 2 ]; then
	echo 'usage: catalog.sh ROOT.pem SNAPSHOT' >&2
	exit 2
fi
anchor=$(realpath "$1")
snapshot=$(realpath "$2")
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(realpath "$(mktemp -d)")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cd "$root"
cc=${CC:-cc}
jsmn=${JSMN_DIR:-external/bsd/ntp/dist/libjsmn}
fetch=${FETCH_DIR:-external/bsd/fetch/dist/libfetch}
inc="-Icommon/lib/libemberupdate -Iusr.sbin/ember-update -DJSMN_PARENT_LINKS"
"$cc" -Wall -Wextra -Werror ${CPPFLAGS:-} $inc -I"$jsmn" -I"$fetch" \
    -Dtime=archived_clock -c usr.sbin/ember-update/delivery.c -o "$tmp/delivery.o"
"$cc" -Wall -Wextra -Werror ${CPPFLAGS:-} $inc -I"$jsmn" -I"$fetch" \
    common/lib/libemberupdate/json.c "$jsmn/jsmn.c" usr.sbin/ember-update/catalog.c \
    usr.sbin/ember-update/local.c usr.sbin/ember-update/verify.c \
    usr.sbin/ember-update/package.c usr.sbin/ember-update/tests/catalog.c \
    "$tmp/delivery.o" ${LDFLAGS:-} -lcrypto -lz -o "$tmp/catalog"
cd "$tmp"
"$tmp/catalog" "$anchor" "$snapshot"
