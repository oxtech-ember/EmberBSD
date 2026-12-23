#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD; CPU load governor decision checks.
set -eu
: "${CC:?Select the native SDK compiler}"
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/cpugov.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
"$CC" -std=c11 -Wall -Wextra -Werror -I"$src/sys/kern" \
    "$src/ember/tools/cpugov-policy-test.c" -o "$work/test"
"$work/test"
