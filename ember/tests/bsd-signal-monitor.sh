#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Check the polled signal monitor of the BSD wpa_supplicant driver.
# Origin: EmberBSD; the functions come from the prepared Ports WPA source.
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
wpa=${EMBER_WPA_SOURCE:?Set EMBER_WPA_SOURCE to the prepared Ports WPA source}
driver=$wpa/src/drivers/driver_bsd.c
work=$(mktemp -d "${TEST_OBJDIR:-${TMPDIR:-/tmp}}/bsd-signal-monitor.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
awk '/^#define BSD_SIGNAL_MONITOR_INTERVAL/ {print}' "$driver" > "$work/monitor.h"
for fn in bsd_sta_signal_monitor_timeout bsd_sta_signal_monitor; do
    awk -v fn="$fn" '
        $0 ~ "^" fn "\\(" {copy=1; print prev}
        copy {print} copy && /^}/ {exit}
        {prev=$0}' "$driver" >> "$work/monitor.h"
done
grep -q '^bsd_sta_signal_monitor(' "$work/monitor.h"
cp "$src/ember/tools/bsd-signal-monitor.c" "$work/check.c"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
    -I"$work" "$work/check.c" -o "$work/check"
${TEST_RUNNER:-} "$work/check"
