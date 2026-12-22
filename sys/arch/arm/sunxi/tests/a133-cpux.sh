#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD; A100/A133 CPU clock, speed class and thermal checks.
set -eu
: "${CC:?Select the native SDK compiler}"
[ "$#" -eq 0 ] || { echo "usage: $0" >&2; exit 2; }
tests=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/a133-cpux.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
for t in t_a133_cpux t_a133_cpux_pll t_a133_speed t_a133_ths; do
	"$CC" -std=c11 -Wall -Wextra -Werror -Wno-unused-function \
	    -Wno-unused-parameter -I"$tests/../../.." \
	    ${A133_CPUX_TEST_CFLAGS:-} "$tests/$t.c" -o "$work/$t"
	if [ -n "${TEST_RUNNER:-}" ]; then "$TEST_RUNNER" "$work/$t"; else "$work/$t"; fi
done
