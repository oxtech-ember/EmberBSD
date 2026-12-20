#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
# Exercise the final poweroff path without a scheduler or a cross-call queue.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
arm=$here/../../sys/arch/arm/arm
work=$(mktemp -d "${TMPDIR:-/tmp}/psci-poweroff.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
awk '/^#define[[:space:]]+PSCI_AFFINITY_INFO_/ { print }' \
    "$arm/psci.h" > "$work/psci-poweroff.inc"
awk '
    /^psci_setfunc\(/ { in_func=1 }
    in_func && /^}/ { in_func=0; copy=1; next }
    copy { print }
' "$arm/psci.c" >> "$work/psci-poweroff.inc"
${CC:-cc} ${CFLAGS:--O2 -g} -std=gnu11 -Wall -Wextra -Werror -UNDEBUG \
    -I "$work" "$here/psci-poweroff.c" -o "$work/check"
"$work/check"
