#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run as root on NetBSD. The test creates only temporary files.
set -eu
test "$(id -u)" -eq 0 || { echo 'Run as root to test file ownership' >&2; exit 1; }
umask 022
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
eu=$root/common/lib/libemberupdate
jsmn=${JSMN_SOURCE:-$root/external/bsd/ntp/dist/libjsmn}
guard=$root/libexec/ember-install-slot
slots=$root/libexec/ember-os-slot

cat >"$tmp/test.c" <<'C'
#include "guard.c"

int
main(int argc, char **argv)
{
	struct content c = {0};

	if (argc == 3 || (argc == 4 && !strcmp(argv[3], "names"))) {
		struct stat st;

		if (stat(argv[1], &st))
			return 1;
		scan(argv[1], argv[2], "home", st.st_dev, &c, argc == 3);
		printf("%u:%s\n", c.unique, c.incomplete ? "true" : "false");
		return 0;
	}
	if (argc != 2)
		return 1;
	inspect_health(argv[1], &c, 1, 0);
	printf("%s:%s:%s\n", c.plan_sha256, c.health_sha256,
	    c.health_timeout ? "true" : "false");
	return 0;
}
C

"${CC:-cc}" -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -DJSMN_PARENT_LINKS -I"$guard" -I"$slots" -I"$eu" -I"$jsmn" \
    -I"$root/usr.sbin/ember-update" \
    "$tmp/test.c" "$guard/equal.c" "$slots/layout.c" "$eu/json.c" "$jsmn/jsmn.c" \
    -Wl,--gc-sections -o "$tmp/test"

slot=$tmp/slot
db=$slot/var/db/ember-update
hook=$slot/etc/ember-os-health
state=$db/state.json
mkdir -p "$slot/etc" "$db"
echo '{}' >"$slot/etc/ember-update-profile.json"
echo '{}' >"$db/installed.json"
printf '#!/bin/sh\nexit 1\n' >"$hook"
chmod 0755 "$hook"
timeout='trial health check timed out'
touch -t 202601010000 "$db/installed.json"
# SHA-256 of the two fixture files, including the final newline.
plan=$(cksum -a sha256 -q "$db/installed.json")
health=$(cksum -a sha256 -q "$hook")
write_state()
{
	printf '{"schema":"%s","status":"%s","last_error":"%s","running_slot":"%s","confirmed_slot":"%s","attempt":{"slot":"%s","sha256":"%s"}}\n' \
	    "${5:-emberbsd.update-state.v1}" "$1" "$2" "$3" "$4" \
	    "${6:-B}" "${7:-$plan}" >"$state"
	touch -t 202601010001 "$state"
}
write_state error "$timeout" B A

expect()
{
	actual=$("$tmp/test" "$slot")
	if [ "$actual" != "$1" ]; then
		echo "FAIL: $2: expected $1, got $actual" >&2
		exit 1
	fi
}

expect "$plan:$health:true" 'prepared root and mode 0644 state'
touch -t 202512310000 "$state"
expect "$plan:$health:false" 'stale state'
touch -r "$db/installed.json" "$state"
expect "$plan:$health:false" 'state as old as the installation record'
write_state error "$timeout" A A
expect "$plan:$health:false" 'state copied from the confirmed root'
write_state error "$timeout" B B
expect "$plan:$health:false" 'wrong confirmed root'
write_state error "$timeout" B A other-schema
expect "$plan:$health:false" 'unknown schema'
write_state error "$timeout" B A emberbsd.update-state.v1 A
expect "$plan:$health:false" 'wrong attempt slot'
write_state error "$timeout" B A emberbsd.update-state.v1 B "$health"
expect "$plan:$health:false" 'wrong attempt digest'
printf '{"schema":"emberbsd.update-state.v1","status":"error","last_error":"%s","running_slot":"B","confirmed_slot":"A"}\n' \
    "$timeout" >"$state"
touch -t 202601010001 "$state"
expect "$plan:$health:false" 'missing attempt identity'
write_state error "$timeout again" B A
expect "$plan:$health:false" 'exact error text'
write_state idle "$timeout" B A
expect "$plan:$health:false" 'exact status'
write_state error "$timeout" B A
chmod 0664 "$state"
expect "$plan:$health:false" 'group-writable state'
chmod 0644 "$state"
printf '{"status":' >"$state"
expect "$plan:$health:false" 'malformed state'
write_state error "$timeout" B A
chmod 0644 "$hook"
expect "$plan::true" 'non-executable health hook'
chmod 0755 "$hook"
chown 65534 "$hook"
expect "$plan::true" 'health hook owned by another user'
chown 0 "$hook"
mv "$hook" "$tmp/hook"
ln -s "$tmp/hook" "$hook"
expect "$plan::true" 'symlink health hook'
rm "$hook"
mv "$tmp/hook" "$hook"
chmod 0775 "$slot/var/db"
expect '::false' 'group-writable database parent'
chmod 0755 "$slot/var/db"
mv "$db" "$tmp/db"
ln -s "$tmp/db" "$db"
expect '::false' 'symlink database parent'
rm "$db"
mv "$tmp/db" "$db"
dd if=/dev/zero of="$hook" bs=1024 count=1025 2>/dev/null
expect "$plan::true" 'oversized health hook'
active=$tmp/active
mkdir -p "$slot/home" "$active/home"
printf 'first\n' >"$slot/home/user"
cp "$slot/home/user" "$active/home/user"
test "$("$tmp/test" "$slot" "$active")" = 0:false
printf 'other\n' >"$active/home/user"
test "$("$tmp/test" "$slot" "$active")" = 1:false
test "$("$tmp/test" "$slot" "$active" names)" = 0:false
chmod 0777 "$active/home"
test "$("$tmp/test" "$slot" "$active")" = 0:true
chmod 0755 "$active/home"
rm "$active/home/user"
test "$("$tmp/test" "$slot" "$active" names)" = 1:false
test "$("$tmp/test" "$slot" "$active")" = 1:false
rm "$slot/home/user"
ln -s stored "$slot/home/user"
ln -s stored "$active/home/user"
test "$("$tmp/test" "$slot" "$active")" = 0:false
rm "$active/home/user"
ln -s elsewhere "$active/home/user"
test "$("$tmp/test" "$slot" "$active")" = 1:false
rm "$slot/home/user" "$active/home/user"
mkfifo "$slot/home/user" "$active/home/user"
test "$("$tmp/test" "$slot" "$active")" = 0:true
echo 'PASS: inactive slot health metadata and protected data comparison'
