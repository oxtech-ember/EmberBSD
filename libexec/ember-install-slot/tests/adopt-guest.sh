#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Guest side of the adoption test. adopt-vm.sh copies it into the disposable
# single-root guest and runs it in stages: pre, adopt, trial and final.
# The rev_* stages check the module revision through later updates.
# The test writes the guest disk. It refuses to run anywhere else.
set -eu
PATH=/sbin:/usr/sbin:/bin:/usr/bin
LC_ALL=C
export PATH LC_ALL
umask 022

in=/var/adopt-in
slot=/usr/libexec/ember-install-slot
out=/var/tmp/adopt-test.out
disk=ld0
opt_in=/etc/ember-adopt-test

fail()
{
	echo "FAIL: $*" >&2
	exit 1
}
pass()
{
	echo "ok: $*"
}

guard()
{
	test "$(id -u)" -eq 0 || fail "run as root"
	test "$(uname -p)" = x86_64 || fail "x86_64 guest only"
	test "$(sysctl -n machdep.dmi.system-product)" = adopt-vm || fail "not the test guest"
	test -f "$opt_in" && test ! -L "$opt_in" || fail "missing opt-in file"
	test "$(cat "$opt_in")" = disposable-adopt-test-v1 || fail "wrong opt-in file"
}

# wedge LABEL: print the wedge name of a GPT label on the test disk.
wedge()
{
	dkctl $disk listwedges | awk -F': |, ' -v l="$1" '$2 == l { print $1; n++ } END { exit !(n == 1) }'
}

# profile OUT MODEL PRODUCT ROOT_A: write an installed profile.
profile()
{
	cat >"$1" <<JSON
{"profile":"adopt-test-amd64","model":["$2"],"kernel":"(GENERIC)",
"module_directory":"stand/amd64/11.2/modules","modules":[],"tree_directory":"","trees":[],
"sets":["boot","base","etc"],"adapter":"efiboot","storage":"ffs",
"target":{"arch":"x86_64","triplet":"x86_64--netbsd","abi":"netbsd-11","runtime":"libc++"},
"roots":{"A":"$4","B":"adopt-b"},"esp":"EFI","reset_provider":"none",
"dmi":{"vendor":"EmberTest","product":"$3"}}
JSON
}

# neg PATTERN ARGS...: the installer must refuse with a message that matches.
neg()
{
	pat=$1
	shift
	if "$slot" adopt "$@" >"$out" 2>&1; then
		cat "$out"
		fail "accepted a bad input: $pat"
	fi
	grep -q -- "$pat" "$out" || { cat "$out"; fail "wrong refusal, wanted: $pat"; }
	pass "refused: $pat"
}

esp_mount()
{
	mkdir -p /mnt/esp
	mount -t msdos -o -l "/dev/$(wedge EFI)" /mnt/esp
}

stage_pre()
{
	guard
	model=$(sysctl -n hw.model)
	profile "$in/profile.json" "$model" adopt-vm adopt-a
	chmod 644 "$in/profile.json"
	# Carry list: everything that the guest needs to start and accept the test key.
	(cd / && for f in etc/rc.conf etc/rc.conf.d etc/myname etc/master.passwd etc/passwd \
	    etc/pwd.db etc/spwd.db etc/group etc/ssh/ssh_host_*_key etc/ssh/ssh_host_*_key.pub \
	    root/.ssh var/app etc/ember-adopt-test; do
		test -e "$f" && echo "$f"
	done) >"$in/carry"
	chmod 644 "$in/carry"
	gpt show -l $disk >/root/gpt.before
	efi | grep '^BootOrder' >/root/order.before || : >/root/order.before
	ok="-n -H $in/health"

	profile "$in/p.model" "Some Other CPU" adopt-vm adopt-a
	profile "$in/p.dmi" "$model" other-product adopt-a
	profile "$in/p.root" "$model" adopt-vm other-a
	neg "hardware profile mismatch: hw.model" $ok "$in" "$in/p.model"
	neg "hardware profile mismatch: machdep.dmi.system-product" $ok "$in" "$in/p.dmi"
	neg "the running root is labelled adopt-a" $ok "$in" "$in/p.root"
	printf '{"slots":{"profile":"x"}}\n' >"$in/p.outer"
	neg 'not the image description' $ok "$in" "$in/p.outer"
	chmod 666 "$in/p.model"
	neg "unsafe or missing" $ok "$in" "$in/p.model"
	rm -f "$in/p.model" "$in/p.dmi" "$in/p.root" "$in/p.outer"

	printf 'not a script\n' >"$in/notscript"
	chmod 755 "$in/notscript"
	neg "must be a script" -n -H "$in/notscript" "$in" "$in/profile.json"
	chmod 777 "$in/health"
	neg "unsafe or missing input" -n -H "$in/health" "$in" "$in/profile.json"
	chmod 755 "$in/health"
	printf 'etc/fstab\n' >"$in/carry.bad"
	neg "invalid carry entry" $ok -c "$in/carry.bad" "$in" "$in/profile.json"
	printf '../etc/passwd\n' >"$in/carry.bad"
	neg "invalid carry entry" $ok -c "$in/carry.bad" "$in" "$in/profile.json"
	neg "slot B is too small" $ok -s 1m "$in" "$in/profile.json"
	neg "no free space\|failed" $ok -s 100g "$in" "$in/profile.json"
	neg "invalid loader argument" $ok -b "console=x" "$in" "$in/profile.json"
	neg "usage" -n "$in" "$in/profile.json"

	# A damaged descriptor must not match its plan.
	rm -rf /var/adopt-bad
	mkdir -m 700 /var/adopt-bad
	cp "$in"/*.tar.xz "$in/plan.json" /var/adopt-bad/
	sed 's/"generation": 1/"generation": 2/' "$in/update.json" >/var/adopt-bad/update.json
	neg "OS descriptor does not match plan\|generation mismatch" $ok /var/adopt-bad "$in/profile.json"
	rm -rf /var/adopt-bad

	# The ESP is mounted by the administrator: adoption must not share the mount.
	esp_mount
	neg "the ESP is mounted" $ok "$in" "$in/profile.json"
	# A file that adoption owns, with other content, is an unclear state.
	mkdir -p /mnt/esp/EFI/EmberBSD
	echo old >/mnt/esp/EFI/EmberBSD/old-file
	umount /mnt/esp
	esp_mount
	umount /mnt/esp
	# An existing enrolment is not adopted again.
	esp_mount
	printf 'A' >/mnt/esp/EFI/EmberBSD/osgood.dat
	umount /mnt/esp
	neg "ESP already holds slot state" $ok "$in" "$in/profile.json"
	esp_mount
	rm /mnt/esp/EFI/EmberBSD/osgood.dat
	umount /mnt/esp

	# A system that has an A/B profile is not a single-root system.
	cp "$in/profile.json" /etc/ember-update-profile.json
	neg "already has an A/B" $ok "$in" "$in/profile.json"
	rm /etc/ember-update-profile.json

	# Everything above checked only. Nothing was written.
	gpt show -l $disk >/root/gpt.after
	cmp /root/gpt.before /root/gpt.after || fail "a refused adoption changed the GPT"
	test "$(efi | grep '^BootOrder' || :)" = "$(cat /root/order.before)" || fail "BootOrder changed"
	pass "no refused run changed the disk"

	"$slot" adopt -n -H "$in/health" -c "$in/carry" -b -v "$in" "$in/profile.json" | tee "$out"
	grep -q "checks passed" "$out" || fail "the check run did not pass"
	gpt show -l $disk | cmp - /root/gpt.before || fail "the check run changed the GPT"
	pass "check run"
	echo PRE-OK
}

stage_adopt()
{
	guard
	order=$(cat /root/order.before)
	a_wedge=$(wedge adopt-a)
	cp /netbsd /root/netbsd.a
	cp /etc/fstab /root/fstab.a
	"$slot" adopt -H "$in/health" -c "$in/carry" -b -v "$in" "$in/profile.json" | tee "$out"
	grep -q "armed for one trial boot" "$out" || fail "adoption did not finish"
	pass "adopt finished"
	test -z "$(ls /var/tmp | grep '^ember-adopt\.' || :)" || fail "work directory left behind"

	# Partition: ESP 1, swap 2, A 3, B 4.
	b=$(wedge adopt-b)
	gpt show -l $disk | awk '$3 == 4 && $4 == "GPT" && $NF == "adopt-b" { f = 1 } END { exit !f }' ||
	    fail "slot B is not GPT index 4"
	fsck_ffs -fn "/dev/r$b" >/dev/null || fail "slot B does not check clean"
	pass "slot B partition and file system"

	# Slot B tree.
	mkdir -p /mnt/b
	mount -t ffs -o ro "/dev/$b" /mnt/b
	r=/mnt/b
	test -f $r/netbsd || fail "slot B kernel missing"
	tar -xJOf "$in/boot.tar.xz" ./netbsd | cmp - $r/netbsd || fail "slot B kernel differs"
	tar -xJOf "$in/boot.tar.xz" ./modules/fixture.kmod |
	    cmp - "$r/stand/amd64/11.2/modules/fixture/fixture.kmod" ||
	    fail "slot B lost a module absent from the old profile"
	if [ -f "$r/etc/modules.conf" ]; then
		! grep -q '^fixture[[:space:]]*$' "$r/etc/modules.conf" ||
		    fail "the installer enabled an optional module"
	fi
	cmp "$in/profile.json" $r/etc/ember-update-profile.json || fail "profile not installed"
	test -x $r/etc/ember-os-health || fail "health check missing"
	cmp "$in/update.json" $r/var/db/ember-update/os-release.json || fail "os-release.json"
	cmp "$in/etc.tar.xz" $r/var/db/ember-update/etc.tar.xz || fail "etc baseline"
	cmp "$in/plan.json" $r/var/db/ember-update/installed.json || fail "installed.json"
	grep -qx 'NAME=adopt-b	/	ffs	rw	1 1' $r/etc/fstab ||
	    grep -Eq '^NAME=adopt-b[[:space:]]+/[[:space:]]+ffs' $r/etc/fstab || fail "root entry"
	grep -qx 'NAME=EFI /boot msdos rw,-l 0 2' $r/etc/fstab || fail "ESP entry"
	! grep -q '/efi' $r/etc/fstab || fail "A's ESP entry carried over"
	test "$(cat $r/var/app/data/marker)" = "carried data" || fail "application data"
	test "$(cat $r/etc/rc.conf.d/adopt_local)" = "adopt_local=YES" || fail "rc.conf.d"
	grep -qx 'adopt_local_setting=YES' $r/etc/rc.conf || fail "rc.conf"
	grep -qx 'certctl_init=YES' $r/etc/rc.conf || fail "image policy"
	grep -qx 'ember_update=NO' $r/etc/rc.conf || fail "site policy overridden"
	test "$(cat $r/etc/myname)" = adopt-vm || fail "myname"
	cmp /etc/ssh/ssh_host_ed25519_key $r/etc/ssh/ssh_host_ed25519_key || fail "host key"
	test -f $r/root/.ssh/authorized_keys || fail "root ssh keys"
	test -c $r/dev/null && test -c $r/dev/console || fail "device nodes"
	test -x $r/usr/libexec/ember-os-slot || fail "ember-os-slot"
	umount /mnt/b
	pass "slot B contents"

	# Slot A: unchanged.
	cmp /netbsd /root/netbsd.a || fail "A kernel changed"
	cmp /etc/fstab /root/fstab.a || fail "A fstab changed"
	test ! -e /etc/ember-update-profile.json || fail "A got a profile"
	pass "slot A unchanged"

	# ESP.
	esp_mount
	e=/mnt/esp/EFI/EmberBSD
	test -f /mnt/esp/EFI/BOOT/bootx64.efi || fail "default loader removed"
	test -f /mnt/esp/boot.cfg || fail "old boot.cfg removed"
	cmp /mnt/esp/EFI/BOOT/bootx64.efi $e/bootx64.efi || fail "loader"
	test "$(cat $e/reset-provider)" = none || fail "reset-provider"
	test "$(cat $e/osgood.dat)" = A && test "$(cat $e/osback.dat)" = A || fail "confirmed slot"
	test "$(cat $e/osnext.dat)" = B || fail "trial not armed"
	want="B $(sha256 -q "$in/plan.json")"
	test "$(cat $e/osplan.dat)" = "$want" || fail "osplan.dat"
	test "$(wc -c <$e/osgood.dat | tr -d ' ')" = 1 || fail "marker size"
	grep -qx 'menu=Boot EmberBSD slot A:boot bootpartc:netbsd -v' $e/boot-a.cfg || { cat $e/boot-a.cfg; fail "boot-a.cfg"; }
	grep -qx 'menu=Boot EmberBSD slot B:boot bootpartd:netbsd -v' $e/boot-b.cfg || { cat $e/boot-b.cfg; fail "boot-b.cfg"; }
	test "$(cat /mnt/esp/EFI/EmberBSD/old-file)" = old || fail "old ESP file touched"
	umount /mnt/esp
	pass "ESP records"

	# NVRAM: an entry, BootNext, and BootOrder as before.
	efi -v | grep -q 'EmberBSD A/B' || fail "no boot entry"
	efi | grep -q '^BootNext' || fail "no BootNext"
	test "$(efi | grep '^BootOrder' || :)" = "$order" || fail "BootOrder changed"
	pass "boot entry and BootNext"

	# A second adoption must refuse.
	neg "exists" -n -H "$in/health" "$in" "$in/profile.json"
	echo ADOPT-OK
}

stage_trial()
{
	guard
	b=$(wedge adopt-b)
	mount | grep -q "^/dev/$b on / " || fail "not running from slot B"
	pass "running from slot B"
	test -f /var/db/ember-update/installed.json || fail "not the adopted root"
	i=0
	while [ $i -lt 40 ]; do
		/usr/libexec/ember-os-slot status >"$out" || :
		if grep -q '"confirmed":"B"' "$out"; then break; fi
		sleep 5
		i=$((i + 1))
	done
	cat "$out"
	grep -q '"running":"B"' "$out" || fail "slot status: running"
	if ! grep -q '"confirmed":"B"' "$out"; then
		/usr/sbin/ember-update boot || fail "ember-update boot"
		/usr/libexec/ember-os-slot status >"$out"
		cat "$out"
	fi
	grep -q '"confirmed":"B"' "$out" || fail "slot B was not confirmed"
	grep -q '"next":null' "$out" || fail "next not cleared"
	e=/boot/EFI/EmberBSD
	test "$(cat $e/osgood.dat)" = B && test "$(cat $e/osback.dat)" = B || fail "markers after confirm"
	test "$(cat $e/osnext.dat)" = - || fail "osnext after confirm"
	/usr/sbin/ember-update status | grep -q '"confirmed_slot":"B"' || fail "update state"
	pass "trial confirmed"
	echo TRIAL-OK
}

stage_final()
{
	guard
	b=$(wedge adopt-b)
	mount | grep -q "^/dev/$b on / " || fail "second boot is not slot B"
	/usr/libexec/ember-os-slot status | grep -q '"confirmed":"B"' || fail "not confirmed after restart"
	a=$(wedge adopt-a)
	fsck_ffs -fn "/dev/r$a" >/dev/null || fail "slot A does not check clean"
	mkdir -p /mnt/a
	mount -t ffs -o ro "/dev/$a" /mnt/a
	test -f /mnt/a/netbsd && test ! -e /mnt/a/etc/ember-update-profile.json || fail "slot A changed"
	umount /mnt/a
	pass "second boot, slot A intact"
	echo FINAL-OK
}

# The recorded revision of the modules of the running root.
revdir=/stand/amd64/11.2/modules

# expect RUNNING MODULES MATCH: what status says, also to an ordinary user.
expect()
{
	want="\"revision\":{\"running\":\"$1\",\"modules\":\"$2\",\"match\":$3}"
	/usr/sbin/ember-update status >"$out" || fail "status"
	grep -qF "$want" "$out" || { cat "$out"; fail "status, wanted $want"; }
	su -m nobody -c '/usr/sbin/ember-update status' | grep -qF "$want" ||
	    fail "status for an ordinary user"
	test "$(cat $revdir/REVISION)" = "$2" || fail "$revdir/REVISION"
	pass "running ${1%??????????????????????????????}, modules ${2%??????????????????????????????}, match $3"
}

# confirmed SLOT: the boot check accepts the running slot.
confirmed()
{
	i=0
	while [ $i -lt 60 ]; do
		/usr/libexec/ember-os-slot status >"$out" || :
		if grep -q "\"running\":\"$1\"" "$out" &&
		    grep -q "\"confirmed\":\"$1\"" "$out"; then
			return 0
		fi
		sleep 5
		i=$((i + 1))
	done
	cat "$out"
	/usr/sbin/ember-update boot || :
	/usr/libexec/ember-os-slot status | grep -q "\"confirmed\":\"$1\"" ||
	    fail "slot $1 was not confirmed"
}

# other_revision SLOT: print the record in the root that does not run.
other_revision()
{
	mkdir -p /mnt/other
	mount -t ffs -o ro "/dev/$(wedge adopt-$1)" /mnt/other || fail "mount slot $1"
	cat /mnt/other$revdir/REVISION || :
	umount /mnt/other
}

commits()
{
	first=$(cat /var/app/commit)
	next=$(printf '%040d' 0 | tr 0 2)
	local_build=$(printf '%040d' 0 | tr 0 3)
}

stage_rev_update()
{
	guard
	commits
	expect "$first" "$first" true
	"$slot" prepare A /var/app/next --overwrite-foreign >"$out" 2>&1 ||
	    { cat "$out"; fail "prepare A"; }
	expect "$first" "$first" true
	test "$(other_revision a)" = "$next" || fail "record of the new slot"
	/usr/libexec/ember-os-slot arm A || fail "arm A"
	pass "update installed in slot A"
	echo REV-UPDATE-OK
}

stage_rev_updated()
{
	guard
	commits
	confirmed A
	expect "$next" "$next" true
	/usr/sbin/ember-update rollback -y >"$out" 2>&1 || { cat "$out"; fail "rollback"; }
	test "$(other_revision b)" = "$first" || fail "record of the previous slot"
	pass "rollback armed"
	echo REV-UPDATED-OK
}

stage_rev_rolled_back()
{
	guard
	commits
	confirmed B
	expect "$first" "$first" true
	test "$(other_revision a)" = "$next" || fail "the rollback changed slot A"
	# A kernel that someone copies in place, without the updater.
	cp -p /netbsd /root/netbsd.installed
	cp /var/app/local/netbsd /netbsd
	sync
	pass "rolled back; kernel replaced by hand"
	echo REV-ROLLED-BACK-OK
}

stage_rev_mismatch()
{
	guard
	commits
	expect "$local_build" "$first" false
	cp -p /root/netbsd.installed /netbsd
	sync
	# Leave the installation running for the power cut.
	nohup "$slot" prepare A /var/app/next >/var/tmp/rev-cut.log 2>&1 </dev/null &
	echo REV-MISMATCH-OK
}

stage_rev_after_cut()
{
	guard
	commits
	b=$(wedge adopt-b)
	mount | grep -q "^/dev/$b on / " || fail "the cut left slot B"
	/usr/libexec/ember-os-slot status >"$out"
	cat "$out"
	grep -q '"confirmed":"B"' "$out" || fail "slot B is not confirmed"
	grep -q '"next":null' "$out" || fail "the unfinished slot is armed"
	! grep -q '"prepared":"A"' "$out" || fail "the unfinished slot counts as prepared"
	expect "$first" "$first" true
	pass "power cut: the confirmed slot and its record remain"
	# The same slot takes a local kernel: its record is the build of that kernel.
	"$slot" prepare-kernel A /var/app/local >"$out" 2>&1 ||
	    { cat "$out"; fail "prepare-kernel A"; }
	test "$(other_revision a)" = "$local_build" || fail "record of the local kernel"
	expect "$first" "$first" true
	pass "local kernel records its own build"
	echo REV-AFTER-CUT-OK
}

case ${1-} in
rev_update|rev_updated|rev_rolled_back|rev_mismatch|rev_after_cut) "stage_$1" ;;
pre) stage_pre ;;
adopt) stage_adopt ;;
trial) stage_trial ;;
final) stage_final ;;
*) echo "usage: $0 pre|adopt|trial|final|rev_STAGE" >&2; exit 2 ;;
esac
