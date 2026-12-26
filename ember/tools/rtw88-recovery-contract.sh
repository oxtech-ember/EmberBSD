#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD native Wi-Fi contract tests, AI-assisted.
# Run the real fault, close, start, stop and detach bodies of rtw88_net.c
# against a single-threaded kernel model with injected faults.
set -eu
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$tools/rtw88-fixture-runner.subr"
src=$root/sys/dev/ic/rtw88_net.c

# body NAME TYPE: one function of the driver, verbatim.
body()
{
	awk -v name="^$1\\\\(" -v type="$2" '
	    $0 ~ name { print type; copying = 1 }
	    copying { print } copying && /^}/ { done = 1; exit }
	    END { exit !done }' "$src"
}

# A tree without recovery runs the same scenarios and must lose the link.
old=
if ! grep -q '^/\* Fault recovery: begin\. \*/$' "$src"; then
	old=-DOLD_CODE
fi
{
	body rtw88_net_prepare_locked 'static int'
	body rtw88_net_prepare_release_locked 'static void'
	body rtw88_net_same_identity 'static int'
	body rtw88_net_state_schedule_locked 'static void'
	body rtw88_net_state_idle_locked 'static void'
	body rtw88_net_state_current_locked 'static int'
	body rtw88_net_fault_locked 'static void'
	body rtw88_net_fault 'static void'
	body rtw88_net_state_fail 'static void'
	body rtw88_net_state_complete 'static int'
	body rtw88_net_state_async 'static void'
	body rtw88_net_stop_async 'static void'
	body rtw88_net_stop 'static void'
	body rtw88_net_init_async 'static int'
	body rtw88_net_init 'static int'
	body rtw88_net_ioctl 'static int'
	body rtw88_net_detach_async 'static int'
	body rtw88_net_sta_quiet_async 'static void'
	body rtw88_net_sta_quiet 'static void'
	body rtw88_net_sta_csa 'static void'
	body rtw88_net_scan_probe_admit 'static int'
	body rtw88_net_scan 'static void'
} > "$out/driver.inc"
: > "$out/recovery.inc"
if [ -z "$old" ]; then
	awk '/^\/\* Fault recovery: begin\. \*\/$/ { copying = 1 }
	    copying { print }
	    /^\/\* Fault recovery: end\. \*\/$/ { done = 1; exit }
	    END { exit !done }' "$src" > "$out/recovery.inc"
	awk '/^rtw88_sdio_hci_status\(/ { print "static int"; copying = 1 }
	    copying { print } copying && /^}/ { done = 1; exit }
	    END { exit !done }' "$root/sys/dev/sdmmc/rtw88_sdio_hci.c" \
	    > "$out/hci-status.inc"
fi

"$HOST_CC" -std=c11 -D_DEFAULT_SOURCE -D_NETBSD_SOURCE -Wall -Wextra -Werror \
    -Wno-unused-function -Wno-unused-parameter $old ${RTW88_TEST_CFLAGS:-} \
    -I"$out" -I"$root/sys/dev/ic" \
    "$tools/rtw88-recovery-contract.c" -o "$out/test"
run_test "$out/test"
printf "%s\n" "rtw88 fault recovery: PASS"
