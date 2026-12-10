#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Use NETBSD_SYS for an external sys tree and JSMN_DIR for an external jsmn.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
eu=$root/common/lib/libemberupdate
sys=${NETBSD_SYS:-$root/sys}
jsmn=${JSMN_DIR:-$root/external/bsd/ntp/dist/libjsmn}
mkdir "$tmp/sys"
ln -s "$sys/sys/wdog.h" "$tmp/sys/wdog.h"
cat > "$tmp/sha2.h" <<'HEADER'
#define SHA256_DIGEST_STRING_LENGTH 65
char *SHA256_File(const char *, char *);
HEADER
"${CC:-cc}" -Wall -Wextra -Werror -Wno-unused-parameter -DJSMN_PARENT_LINKS \
    -I"$tmp" -I"$eu" -I"$jsmn" "$root/libexec/ember-os-slot/tests/confirm.c" \
    "$eu/json.c" "$jsmn/jsmn.c" -o "$tmp/confirm"
"$tmp/confirm"
