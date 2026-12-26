#!/bin/sh
# Origin: EmberBSD - test of a133-boot-health.rc with stub tools. AI-assisted.
# SPDX-License-Identifier: BSD-2-Clause
#
# Run on EmberBSD, as any user: sh ember/boot/test-a133-boot-health.sh
# The rc script runs with a stub timer, slot tool and sysctl.  Nothing touches
# a real watchdog.  One round of the feed loop takes one second.

set -u
src=$(cd "$(dirname "$0")" && pwd) || exit 1
rc=${1:-$src/a133-boot-health.rc}
work=$(mktemp -d "${TMPDIR:-/tmp}/boot-health.XXXXXX") || exit 1
failed=0
trap 'quit; rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

mkdir "$work/bin"
# The timer takes 16 seconds at most, like sunxiwdt.
cat >"$work/bin/wdogctl" <<'EOF'
#!/bin/sh
case ${1:-list} in
list)
	echo "Available watchdog timers:"
	if [ -s "$T/armed" ]; then
		echo "	sunxiwdt0, 16 second period [armed, external tickle]"
	else
		echo "	sunxiwdt0, 16 second period"
	fi ;;
-d)	echo disarm >>"$T/calls"; : >"$T/armed" ;;
-e)	echo "arm $3" >>"$T/calls"
	[ "$3" -le 16 ] || exit 1
	echo "$3" >"$T/armed" ;;
-t)	echo tickle >>"$T/calls" ;;
esac
EOF
printf '#!/bin/sh\ncat "$T/slot"\n' >"$work/bin/slot"
printf '#!/bin/sh\ncat "$T/drm"\n' >"$work/bin/sysctl"
printf '#!/bin/sh\necho "$*" >>"$T/log"\n' >"$work/bin/logger"
chmod 755 "$work/bin/"*

slot()
{
	printf '{"running":"%s","confirmed":"%s","next":null}\n' "$1" "$2" \
	    >"$T/slot"
}

# A counted boot: the loader armed the timer, and the count is 1.
boot()
{
	quit
	T=$work/$1
	mkdir -p "$T"
	export T
	: >"$T/calls"; : >"$T/log"; : >"$T/product.log"; : >"$T/beat"
	echo 16 >"$T/armed"
	echo 0 >"$T/drm"
	printf 1 >"$T/count"
	slot B B
	export PATH="$work/bin:/sbin:/usr/sbin:/bin:/usr/bin"
	export a133_boot_health_log="$T/product.log"
	export a133_boot_health_pattern=first_frame
	export a133_boot_health_count="$T/count"
	export a133_boot_health_slot="$work/bin/slot"
	export a133_boot_health_wdogctl="$work/bin/wdogctl"
	export a133_boot_health_sysctl="$work/bin/sysctl"
	export a133_boot_health_period=60
	export a133_boot_health_interval=1
	export a133_boot_health_wait=6
	export a133_boot_health_misses=3
	export a133_boot_health_stable=6
	export a133_boot_health_clean=2
	export a133_boot_health_probe="$T/probe"
	export a133_boot_health_alive=
	export a133_boot_health_alive_age=3
	export a133_boot_health_pidfile="$T/pid"
	export a133_boot_health_seen="$T/seen"
	export a133_boot_health_mine="$T/mine"
}

quit()
{
	[ -n "${T:-}" ] && [ -f "$T/pid" ] && kill -KILL "$(cat "$T/pid")" \
	    2>/dev/null
	return 0
}

run() { sh "$rc" "one$1" >/dev/null 2>&1; }
frame() { echo first_frame >>"$T/product.log"; }
tickles() { grep -c '^tickle' "$T/calls"; }
armed() { cat "$T/armed"; }
count() { cat "$T/count"; }

check()
{
	if [ "$2" = "$3" ]; then
		echo "ok   $1"
	else
		echo "FAIL $1: want '$3', got '$2'"
		failed=1
	fi
}

# Feeds continue, or they stopped, over three rounds.
feeding()
{
	n=$(tickles); sleep 3
	if [ "$(tickles)" -gt "$n" ]; then echo yes; else echo no; fi
}

boot confirmed
run start; sleep 1; frame; sleep 4
check "arms with the nearest period" "$(armed)" 16
check "feeds" "$(feeding)" yes
sleep 4
check "clears the count after the stable rounds" "$(count)" 0
: >"$T/armed"; sleep 3
check "arms again after a disarm from outside" "$(armed)" 16
run stop
check "stop disarms" "$(armed)" ""
check "no feed after stop" "$(feeding)" no

boot trial
slot B A
run start; sleep 1; frame; sleep 4
check "trial: no timer command" "$(cat "$T/calls")" ""
check "trial: count stays" "$(count)" 1
run stop
check "trial: stop leaves the loader timer" "$(armed)" 16

boot confirm
slot B A
run start; sleep 1; frame; sleep 3
slot B B; sleep 4
check "after confirm: feeds" "$(feeding)" yes

boot early
run start; sleep 1
run stop
check "confirmed slot: stop before the first frame disarms" "$(armed)" ""

boot reboot
run start; sleep 1; frame; sleep 5
n=$(tickles)
kill -TERM "$(cat "$T/pid")"; sleep 3
check "reboot: one more feed at least" "$([ "$(tickles)" -gt "$n" ] && echo yes)" yes
check "reboot: the kernel gets an armed timer" "$(armed)" 16
check "reboot: a clean boot clears the count" "$(count)" 0

boot shortboot
export a133_boot_health_clean=100
run start; sleep 1; frame; sleep 4
kill -TERM "$(cat "$T/pid")"; sleep 3
check "early reboot: count stays" "$(count)" 1

boot disk
export a133_boot_health_probe="$T/missing/probe"
run start; sleep 1; frame; sleep 8
check "disk fault: the feed stops" "$(feeding)" no
check "disk fault: count stays" "$(count)" 1

boot gpu
run start; sleep 1; frame; sleep 4
echo 1 >"$T/drm"; sleep 5
check "dead GPU: the feed stops" "$(feeding)" no

boot beat
export a133_boot_health_alive="$T/beat"
run start; sleep 1; frame; sleep 3
check "fresh heartbeat: feeds" "$(feeding)" yes
sleep 7
check "stale heartbeat: the feed stops" "$(feeding)" no

boot nocount
rm "$T/count"
run start; sleep 1; frame; sleep 9
check "no boot limit: no timer command" "$(cat "$T/calls")" ""

boot noframe
run start; sleep 9
check "no first frame: no timer command" "$(cat "$T/calls")" ""

quit
[ $failed = 0 ] && echo "PASS" || echo "FAIL"
exit $failed
