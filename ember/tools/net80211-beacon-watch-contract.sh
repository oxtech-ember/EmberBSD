#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
: "${CC:?select CC using the SDK run-native-check command}"
case ${BEACON_WATCH_ANALYZE:-0} in 0|1) ;; *) exit 2 ;; esac
[ "$#" -eq 0 ] || exit 2
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src=$(CDPATH= cd -- "$tools/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/net80211-watch.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
python3 "$tools/net80211-beacon-watch-contract.py" "$src" "$work"
"$CC" -std=c11 -Wall -Wextra -Werror ${BEACON_WATCH_CFLAGS:-} -I"$work" \
    "$tools/net80211-beacon-watch-contract.c" -o "$work/test"
if [ -n "${TEST_RUNNER:-}" ]; then "$TEST_RUNNER" "$work/test"; else "$work/test"; fi
if [ "${BEACON_WATCH_ANALYZE:-0}" = 1 ]; then
    cppcheck --enable=warning,performance,portability --error-exitcode=1 \
        --check-level=exhaustive -I"$work" \
        "$tools/net80211-beacon-watch-contract.c"
    "${CSA:-clang}" --analyze -std=c11 -Wall -Werror \
        -Xanalyzer -analyzer-output=text -Xanalyzer -analyzer-werror \
        -I"$work" "$tools/net80211-beacon-watch-contract.c" \
        -o "$work/test.plist"
fi
