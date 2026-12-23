#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# The update service setting that a rollback leaves in an older root.
# Set CC to the selected compiler.  The optional argument is a built
# ember-update.
set -eu
client=${1:+$(realpath "$1")}
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cd "$root"
"${CC:-cc}" -Wall -Wextra -Werror -Ilibexec/ember-install-slot \
    -Ilibexec/ember-os-slot -Icommon/lib/libemberupdate \
    libexec/ember-install-slot/oldservice.c \
    libexec/ember-install-slot/tests/oldservice.c -o "$tmp/oldservice"

slot=$tmp/slot
mkdir -p "$slot/etc/rc.conf.d" "$slot/usr/sbin"
printf '/var/db/ember-update/state.json' >"$tmp/older"
printf 'x\0/var/db/ember-update/hold.json\0y' >"$tmp/newer"
conf=$slot/etc/rc.conf.d/ember_update

# Read the settings as rc does: rc.conf first, then the file of the service.
# The test reads the client of the fixture in place of the installed one.
setting() {
	sed "s, /usr/sbin/ember-update , $slot/usr/sbin/ember-update ," \
	    "$conf" >"$tmp/conf"
	sh -c 'ember_update=$1; . "$2"; echo $ember_update' sh "$1" "$tmp/conf"
}
expect() {
	[ "$(setting "$1")" = "$2" ] ||
	    { echo "FAIL: $3: ember_update=$(setting "$1"), expected $2"; exit 1; }
}

cp "$tmp/newer" "$slot/usr/sbin/ember-update"
"$tmp/oldservice" "$slot"
[ ! -e "$conf" ] || { echo "FAIL: a new client needs no setting"; exit 1; }

rm "$slot/usr/sbin/ember-update"
"$tmp/oldservice" "$slot"
[ ! -e "$conf" ] || { echo "FAIL: a root without a client needs no setting"; exit 1; }

cp "$tmp/older" "$slot/usr/sbin/ember-update"
printf 'ember_update_reboot=ask' >"$conf"
"$tmp/oldservice" "$slot"
"$tmp/oldservice" "$slot"
[ "$(grep -c 'ember-update rollback' "$conf")" = 1 ] ||
    { echo "FAIL: the setting must be present once"; exit 1; }
grep -qx 'ember_update_reboot=ask' "$conf" ||
    { echo "FAIL: the site setting is lost"; exit 1; }
expect YES NO "older client, service on"
expect NO NO "older client, service off"

# A later update copies the file to a system with a new client.
cp "$tmp/newer" "$slot/usr/sbin/ember-update"
expect YES YES "new client, service on"
expect NO NO "new client, service off"

if [ -n "$client" ]; then
	cp "$client" "$slot/usr/sbin/ember-update"
	expect YES YES "built client, service on"
	rm "$conf"
	"$tmp/oldservice" "$slot"
	[ ! -e "$conf" ] ||
	    { echo "FAIL: the built client is taken for an older one"; exit 1; }
fi
echo 'PASS: rollback turns off only the service of an older client'
