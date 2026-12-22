#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Run the FIFO probe of com.c for the DesignWare UART against a register model.
set -eu
[ "$#" -eq 0 ] || exit 2
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/dw-apb-fifo.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM

awk '
/Probe for FIFO/ { probe = 1 }
probe && /case COM_TYPE_DW_APB:/ { body = 1; next }
body && /goto fifodelay;/ { found = 1; exit }
body { print }
END { if (!found) exit 1 }
' "$src/sys/dev/ic/com.c" > "$work/probe.inc"

# CFLAGS is an intentional compiler argument list.
${CC:-cc} -std=c11 -Wall -Wextra -Werror ${CFLAGS:-} -I"$work" \
    "$src/ember/tools/dw-apb-uart-fifo-contract.c" -o "$work/test"
if [ -n "${TEST_RUNNER:-}" ]; then
	"$TEST_RUNNER" "$work/test"
else
	"$work/test"
fi
