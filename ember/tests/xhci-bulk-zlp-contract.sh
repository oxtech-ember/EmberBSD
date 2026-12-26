#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Exercise extracted xHCI ZLP production helpers.
# HOST_CC and HOST_CFLAGS select the SDK's native host ABI.
set -eu
[ "$#" -eq 1 ] || { echo "usage: $0 source-tree" >&2; exit 2; }
src=$(CDPATH= cd -- "$1" && pwd)
testdir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/xhci-bulk-zlp.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc=${HOST_CC:-${CC:?set HOST_CC or CC to the SDK host compiler}}
extract() {
	printf '%s\n' 'static bool' >> "$work/production.h"
	awk -v name="$1" '$0 ~ "^" name "[(]" { copy=1 }
	    copy { print }
	    copy && /^}/ { found=1; exit }
	    END { if (!found) exit 1 }' "$src/sys/dev/usb/xhci.c" \
	    >> "$work/production.h"
}
: > "$work/production.h"
extract xhci_bulk_zlp
extract xhci_bulk_zlp_event_defer
"$cc" ${HOST_CFLAGS:-${CFLAGS:-}} -std=gnu11 -Wall -Wextra -Werror \
	-I"$work" "$testdir/xhci-bulk-zlp.c" -o "$work/check"
"$work/check"
