#!/bin/sh
# Origin: EmberBSD - test of a133-wifi-health.rc with stub tools. AI-assisted.
# SPDX-License-Identifier: BSD-2-Clause
#
# Run on EmberBSD, as any user: sh ember/boot/test-a133-wifi-health.sh
# The rc script runs with stub tools.  Nothing touches the network and nothing
# reboots.  One round takes one second; the steps are 3, 7 and 11 seconds.

set -u
src=$(cd "$(dirname "$0")" && pwd) || exit 1
rc=${1:-$src/a133-wifi-health.rc}
work=$(mktemp -d "${TMPDIR:-/tmp}/wifi-health.XXXXXX") || exit 1
failed=0
T=
trap 'quit; rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

mkdir "$work/bin"
stub()
{
	{ echo '#!/bin/sh'; cat; } >"$work/bin/$1"
	chmod 755 "$work/bin/$1"
}
stub wpa_cli <<'END'
shift 2
case $1 in
reassociate) echo reassociate >>"$T/calls" ;;
scan) echo scan >>"$T/scans" ;;
scan_results)
	[ ! -f "$T/noscan" ] || exit 255
	echo "bssid / frequency / signal level / flags / ssid"
	cat "$T/networks" ;;
esac
END
stub ifconfig <<'END'
echo "ifconfig $2" >>"$T/calls"
END
stub dhcpcd <<'END'
echo "dhcpcd $1" >>"$T/calls"
END
stub route <<'END'
[ ! -f "$T/noroute" ] || exit 1
echo "    gateway: 192.0.2.1"
END
stub ping <<'END'
[ -f "$T/up" ]
END
stub shutdown <<'END'
echo "shutdown $*" >>"$T/calls"
END
stub logger <<'END'
echo "$*" >>"$T/log"
END
stub sysctl <<'END'
case "$1 $2" in
"-n hw.radio")	[ -f "$T/radio" ] && cat "$T/radio" ;;
"-n hw.touch.trace")
	[ -f "$T/trace" ] || exit 1
	cat "$T/trace" ;;
"-n hw.touch.trace_enable") cat "$T/enabled" ;;
"-w hw.touch.trace_enable=1") echo 1 >"$T/enabled" ;;
*)	exit 1 ;;
esac
END

# A healthy tablet: the gateway answers, the radio is fine, nobody touches.
tablet()
{
	quit
	T=$work/$1
	mkdir -p "$T" || exit 1
	export T
	: >"$T/calls"; : >"$T/scans"; : >"$T/log"; : >"$T/networks"
	: >"$T/up"
	echo 0 >"$T/radio"
	echo 0 >"$T/enabled"
	echo "secret-touch 1 2" >"$T/trace"
	export PATH="$work/bin:/sbin:/usr/sbin:/bin:/usr/bin"
	export a133_wifi_health_interval=1
	export a133_wifi_health_reassociate=3
	export a133_wifi_health_restart=7
	export a133_wifi_health_reboot=11
	export a133_wifi_health_idle=4
	export a133_wifi_health_scan=0
	export a133_wifi_health_recheck=4
	export a133_wifi_health_radio=hw.radio
	export a133_wifi_health_touch=hw.touch
	export a133_wifi_health_state="$T/state"
	export a133_wifi_health_pidfile="$T/pid"
	for tool in wpa_cli ifconfig dhcpcd route ping sysctl shutdown; do
		export "a133_wifi_health_$tool=$work/bin/$tool"
	done
}

quit()
{
	[ -n "$T" ] && [ -f "$T/pid" ] && kill "$(cat "$T/pid")" 2>/dev/null
	return 0
}

run() { sh "$rc" "one$1" >/dev/null 2>&1; }
# Start and let the gateway answer at least once.
up() { run start; sleep 3; }
lost() { rm -f "$T/up"; }
back() { : >"$T/up"; }
dead() { echo 5 >"$T/radio"; }
called() { grep -c "^$1" "$T/calls"; }

check()
{
	if [ "$2" = "$3" ]; then
		echo "ok   $1"
	else
		echo "FAIL $1: want '$3', got '$2'"
		failed=1
	fi
}

tablet healthy
run start; sleep 10
check "a working link causes no action" "$(cat "$T/calls")" ""
check "turns the touch trace on" "$(cat "$T/enabled")" 1

tablet never
lost; dead; run start; sleep 18
check "no action before the gateway ever answered" "$(cat "$T/calls")" ""

# Off unless rc.conf turns it on.
tablet disabled
sh "$rc" start >/dev/null 2>&1; sleep 1
check "disabled by default" "$([ -f "$T/pid" ] && echo ran || echo off)" off

tablet ladder
up; lost; sleep 5
check "reassociates after the first step" "$(called reassociate)" 1
check "no restart yet" "$(called ifconfig)" 0
sleep 5
check "takes the interface down and up" "$(called ifconfig)" 2
check "renews the lease" "$(called 'dhcpcd -n')" 1
sleep 12
check "live radio: no reboot" "$(called shutdown)" 0
check "live radio: no scan" "$(grep -c . "$T/scans")" 0
check "each step once" "$(called reassociate)" 1
back; sleep 3; lost; sleep 5
check "a new outage starts the steps again" "$(called reassociate)" 2

tablet reboot
up; lost; dead; sleep 20
check "dead radio and idle screen: one reboot" \
    "$(called 'shutdown -r now')" 1
sleep 6
check "never two" "$(called shutdown)" 1
quit; : >"$T/calls"; run start; sleep 20
check "no second reboot in the next boot" "$(called shutdown)" 0
back; sleep 3; lost; sleep 20
check "allowed again after the gateway answered" "$(called shutdown)" 1

tablet touched
up; lost; dead
i=0
while [ $i -lt 20 ]; do
	echo "secret-touch $i" >"$T/trace"
	sleep 1
	i=$((i + 1))
done
check "no reboot while the screen is in use" "$(called shutdown)" 0
sleep 8
check "reboots when the screen is idle" "$(called shutdown)" 1

tablet blind
rm "$T/trace"; up; lost; dead; sleep 20
check "no reboot without the touch trace" "$(called shutdown)" 0

tablet neighbours
up; lost; dead
echo "aa:bb 2412 -70 [ESS] secret-neighbour" >"$T/networks"
sleep 24
check "a visible network forbids the reboot" "$(called shutdown)" 0
n=$(grep -c . "$T/scans")
check "looks again, but not each round" \
    "$([ "$n" -ge 2 ] && [ "$n" -le 5 ] && echo yes || echo "$n scans")" yes

tablet old-driver
rm "$T/radio"; up; lost; sleep 20
check "no driver value, empty scan: reboot" "$(called shutdown)" 1

tablet old-driver-blind
rm "$T/radio"; : >"$T/noscan"; up; lost; sleep 20
check "no driver value, no scan: no reboot" "$(called shutdown)" 0

tablet latched-blind
: >"$T/noscan"; up; lost; dead; sleep 20
check "latched transport, no scan: reboot" "$(called shutdown)" 1

tablet no-route
up; : >"$T/noroute"; sleep 5
check "a lost default route counts as an outage" "$(called reassociate)" 1
run stop; : >"$T/calls"; sleep 8
check "stop ends the actions" "$(cat "$T/calls")" ""

quit
check "no name or touch in any log" \
    "$(cat "$work"/*/log | grep -c 'secret')" 0

[ $failed -eq 0 ] && echo "a133 wifi health: PASS"
exit $failed
