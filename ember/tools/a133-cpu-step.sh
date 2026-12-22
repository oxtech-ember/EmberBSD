#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted); test one CPU rate on the A133 tablet.
#
# Run as root on the tablet:  sh a133-cpu-step.sh MHZ [SECONDS]
#
# The script sets the rate, loads all cores with work that it can verify,
# watches the temperature and the voltage, and returns to the start rate.
# It stops at once on a wrong result, at the factory temperature limit, or
# when the rate changes under load.
set -eu

# Factory limits of the YS-M33: the first cooling trip and the highest
# operating-point voltage.
LIMIT_C=80
LIMIT_UV=1180000
SENSOR=${A133_SENSOR:-sun50ia133ths0}
WORKERS=${A133_WORKERS:-4}

die() {
	echo "a133-cpu-step: $*" >&2
	exit 1
}

[ $# -ge 1 ] || die "usage: a133-cpu-step.sh MHZ [SECONDS]"
MHZ=$1
SECS=${2:-300}

node=$(sysctl machdep.cpufreq 2>/dev/null |
    sed -n 's/^machdep\.cpufreq\.\(cpu[0-9]*\)\.target.*/\1/p' | head -n 1)
[ -n "$node" ] || die "no machdep.cpufreq; this kernel has no frequency scaling"
ctl=machdep.cpufreq.$node

case " $(sysctl -n $ctl.available) " in
*" $MHZ "*) ;;
*) die "$MHZ MHz is not available: $(sysctl -n $ctl.available)" ;;
esac

rate() { sysctl -n $ctl.current; }
microvolt() { sysctl -n $ctl.voltage; }
celsius() {
	envstat -d "$SENSOR" |
	    awk -F: '$1 ~ /^ *CPU *$/ { split($2, f, " "); print int(f[1]) }'
}

# A missing or odd reading must stop the run, not pass it.
read_temp() {
	t=$(celsius)
	case $t in
	''|*[!0-9]*) return 1 ;;
	esac
	[ "$t" -gt 0 ]
}

read_temp || die "cannot read the CPU temperature from $SENSOR"
[ "$t" -lt "$LIMIT_C" ] || die "already at $t C"

# The rate to return to is the requested one: during throttling the current
# rate is lower.
start=$(sysctl -n $ctl.target)
[ "$(rate)" = "$start" ] ||
    die "the CPU is at $(rate) MHz, not $start MHz; is it still throttled?"
work=$(mktemp -d "${TMPDIR:-/tmp}/a133-cpu.XXXXXXXX")
pids=
max=$t

# Returns non-zero when the start rate is not back.  A lost terminal must
# not stop it, so the rate is written before anything is printed.
restore() {
	set +e
	trap - EXIT
	trap '' INT TERM HUP PIPE
	: >"$work/stop"
	sysctl -w $ctl.target="$start" >/dev/null 2>&1
	for p in $pids; do
		wait "$p"
	done
	pids=
	back=0
	sysctl -w $ctl.target="$start" >/dev/null 2>&1 || back=1
	[ "$(rate)" = "$start" ] || back=1
	read_temp || t='?'
	echo "after: $(rate) MHz, $(microvolt) uV, $t C (start rate $start MHz)"
	[ $back -eq 0 ] ||
	    echo "RESTORE FAILED: run sysctl -w $ctl.target=$start, or reboot"
	rm -rf "$work"
	return $back
}

dd if=/dev/urandom of="$work/data" bs=65536 count=64 2>/dev/null
ref=$(cksum -a sha256 <"$work/data")

worker() {
	set +e
	while [ ! -e "$work/stop" ]; do
		out=$(gzip -6 -c "$work/data" | gzip -d -c | cksum -a sha256)
		if [ $? -ne 0 ] || [ "$out" != "$ref" ]; then
			echo wrong >>"$work/errors"
		fi
		echo . >>"$work/rounds.$1"
	done
}

echo "before: $start MHz, $(microvolt) uV, $t C"
trap 'restore; exit 1' INT TERM HUP PIPE
trap restore EXIT

sysctl -w $ctl.target="$MHZ" >/dev/null
[ "$(rate)" = "$MHZ" ] || die "FAIL: rate is $(rate) MHz, not $MHZ"
uv=$(microvolt)
[ "$uv" -le "$LIMIT_UV" ] || die "FAIL: $uv uV is above the factory limit"
echo "step: $MHZ MHz, $uv uV, $SECS s of load"

i=0
while [ $i -lt "$WORKERS" ]; do
	worker $i &
	pids="$pids $!"
	i=$((i + 1))
done

end=$(($(date +%s) + SECS))
why=
while [ "$(date +%s)" -lt "$end" ]; do
	sleep 5
	if ! read_temp; then
		why="no temperature reading"
		break
	fi
	[ "$t" -le "$max" ] || max=$t
	now=$(rate)
	uv=$(microvolt)
	echo "$(date +%H:%M:%S) $now MHz $uv uV $t C"
	if [ "$t" -ge "$LIMIT_C" ]; then
		why="temperature $t C"
		break
	fi
	if [ "$now" != "$MHZ" ]; then
		why="rate changed to $now MHz"
		break
	fi
	if [ -e "$work/errors" ]; then
		why="wrong result"
		break
	fi
	for p in $pids; do
		kill -0 "$p" 2>/dev/null || why="a load process died"
	done
	[ -z "$why" ] || break
done

# Let the last round finish, then look at all results.
: >"$work/stop"
for p in $pids; do
	wait "$p" || why=${why:-"a load process failed"}
done
pids=
rounds=$(cat "$work"/rounds.* 2>/dev/null | wc -l | tr -d ' ')
if [ -z "$why" ] && [ -e "$work/errors" ]; then
	why="wrong result"
fi
if [ -z "$why" ] && [ "$rounds" -eq 0 ]; then
	why="no load ran"
fi

restore || why=${why:-"the start rate did not come back"}

if [ -n "$why" ]; then
	echo "FAIL: $MHZ MHz: $why; max $max C, $rounds rounds"
	exit 1
fi
echo "PASS: $MHZ MHz: max $max C, $rounds rounds, no errors"
