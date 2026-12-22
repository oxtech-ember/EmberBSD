#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run the real rc logic with a gated health probe and a private console.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
rc=${1:-$src/etc/rc.d/ember_update}
fixture=$(mktemp -d "${TMPDIR:-/tmp}/rc-manual.XXXXXXXX")
rcpid=
cleanup()
{
    if [ -n "$rcpid" ]; then
        : > "$fixture/release"
        wait "$rcpid" || :
    fi
    rm -rf "$fixture"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

export fixture
cat > "$fixture/update" <<'EOF'
#!/bin/sh
set -eu
case "$1" in
boot)
    if read -r input; then : > "$fixture/stdin-leaked"; fi
    printf '%s\n' 'manual boot stdout'
    printf '%s\n' 'manual boot stderr' >&2
    : > "$fixture/boot-started"
    while [ ! -f "$fixture/release" ]; do sleep 0.05; done
    : > "$fixture/boot-done"
    ;;
booted) : > "$fixture/booted" ;;
watch) : > "$fixture/watch" ;;
*) exit 2 ;;
esac
EOF
chmod 700 "$fixture/update"
: > "$fixture/profile"
printf '%s\n' caller-stdin > "$fixture/input"
cat > "$fixture/harness" <<'EOF'
#!/bin/sh
set -eu
_rc_subr_loaded=:
export _rc_subr_loaded
load_rc_config() { :; }
checkyesno() { [ "$ember_update" = YES ]; }
run_rc_command() { "$command" "$command_args"; }
set -- start
. "$fixture/rc-under-test"
EOF
# Preserve the redirection and startup logic. Substitute only the programs,
# files and console device so the test runs without root or a real console.
sed -e 's|^command=.*|command=$fixture/update|' \
    -e 's|^required_files=.*|required_files=$fixture/profile|' \
    -e 's|/dev/console|$fixture/console|g' "$rc" > "$fixture/rc-under-test"

await()
{
    count=0
    while [ ! -f "$1" ] && [ "$count" -lt 100 ]; do
        sleep 0.05
        count=$((count + 1))
    done
    [ -f "$1" ]
}

(
    ember_update=NO /bin/sh "$fixture/harness" < "$fixture/input"
    # The rest of rc, including getty, can run only after the service returns.
    : > "$fixture/getty-started"
) > "$fixture/caller-output" 2>&1 &
rcpid=$!
await "$fixture/boot-started"
if ! await "$fixture/getty-started"; then
    echo 'manual startup blocked while the boot health check was waiting' >&2
    exit 1
fi
test ! -f "$fixture/boot-done"
: > "$fixture/release"
wait "$rcpid"
rcpid=
await "$fixture/boot-done"
await "$fixture/booted"
test ! -f "$fixture/stdin-leaked"
test ! -f "$fixture/watch"
grep -Fxq 'manual boot stdout' "$fixture/console"
grep -Fxq 'manual boot stderr' "$fixture/console"
test ! -s "$fixture/caller-output"

rm "$fixture/boot-started" "$fixture/booted"
ember_update=YES /bin/sh "$fixture/harness" < "$fixture/input"
await "$fixture/booted"
test -f "$fixture/watch"
test ! -f "$fixture/boot-started"
