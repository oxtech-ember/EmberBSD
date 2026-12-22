#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Build the delta reader for this host and check it against the publisher tool.
# Set CC, CPPFLAGS and LDFLAGS to find the OpenSSL, zlib and zstd of a host.
set -eu
cd "$(dirname "$0")/../../.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/setdelta.XXXXXXXX")
trap 'chmod -R u+w "$tmp"; rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -Wall -Wextra -Werror ${CPPFLAGS:-} -Iusr.sbin/ember-update \
    usr.sbin/ember-update/setdelta.c usr.sbin/ember-update/tests/setdelta.c \
    ${LDFLAGS:-} -lzstd -lcrypto -lz -o "$tmp/setdelta"
python3 usr.sbin/ember-update/tests/setdelta.py "$tmp/setdelta" \
    usr.sbin/ember-update/tools/ember-set-delta.py "$tmp/work"
