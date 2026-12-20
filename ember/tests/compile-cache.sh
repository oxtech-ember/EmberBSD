#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
# Check compiler selection without installing a compiler or writing objects.
set -eu
test "$#" -eq 1 || { echo "Usage: $0 SDK_BMAKE" >&2; exit 2; }
make=$1
src=$(cd "$(dirname "$0")/../.." && pwd -P)
cd "$src"
unset EMBER_CCACHE CC_PRINT_HEADERS CC_PRINT_HEADERS_FILE
select_rule()
{
    rule=$1
    shift
    "$make" -m "$src/share/mk" -f /dev/null CC=clang CXX=clang++ "$@" -V "\${$rule}"
}

for lang in c cc; do
    compile=$(select_rule COMPILE.$lang)
    link=$(select_rule LINK.$lang)
    launcher=/sdk/bin/ccache
    test "$(select_rule COMPILE.$lang EMBER_CCACHE="$launcher")" = "$launcher $compile"
    test "$(select_rule LINK.$lang EMBER_CCACHE="$launcher")" = "$link"
    for trace in CC_PRINT_HEADERS=1 CC_PRINT_HEADERS_FILE=/tmp/headers; do
        test "$(select_rule COMPILE.$lang EMBER_CCACHE="$launcher" "$trace")" = "$compile"
    done
done
test "$(select_rule CC EMBER_CCACHE="$launcher")" = clang
test "$(select_rule CXX EMBER_CCACHE="$launcher")" = clang++
echo "PASS: only C and C++ object rules use the selected launcher"
