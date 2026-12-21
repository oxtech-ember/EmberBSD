#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run on any host with a C compiler. It reads no device and writes only below /tmp.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
"${CC:-cc}" -Wall -Wextra -Werror -I"$root/libexec/ember-install-slot" \
    "$root/libexec/ember-install-slot/tests/adopt_check.c" \
    "$root/libexec/ember-install-slot/adopt_check.c" -o "$tmp/adopt_check"
"$tmp/adopt_check"
