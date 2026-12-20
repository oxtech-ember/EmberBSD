#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run on NetBSD.  It writes only below /tmp and does not open /dev/efi.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
"${CC:-cc}" -Wall -Wextra -Werror \
    "$root/libexec/ember-os-slot/tests/receipt.c" -o "$tmp/receipt"
"$tmp/receipt"
