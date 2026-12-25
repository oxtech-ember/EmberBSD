#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Host side of the adoption test. Run it as root on an EmberBSD amd64 host that
# has QEMU and edk2 firmware. It builds a disposable single-root guest, starts
# it and drives tests/adopt-guest.sh over SSH. It writes only below WORK,
# creates no vnd and touches no host disk.
#
#   adopt-vm.sh image|start|stop|guest STAGE|reboot|cut|all|revision
#
# "all" tests the move to A/B.  "revision" continues from it: an OS update of
# the other slot, a rollback, a kernel that does not match the recorded modules
# and a power cut during an installation.  It needs ember-update in BIN too.
#
# Environment:
#   SETS     directory with base.tar.xz, etc.tar.xz and kern-GENERIC.tar.xz of the release
#   COMMIT   source revision that built the kernel in SETS (40 hex digits)
#   BIN      directory with the ember-install-slot under test; an ember-update
#            there replaces the programs of the base set, in both slots
#   WORK     scratch directory, at least 8 GiB free
#   NBTOOLS  directory with nbmakefs (default /build/xprod/os-tools/bin)
#   PORT     host port for the guest SSH (default 2255)
set -eu
PATH=/usr/pkg/bin:/sbin:/usr/sbin:/bin:/usr/bin
export PATH
: "${SETS:?}" "${COMMIT:?}" "${BIN:?}" "${WORK:?}"
SRC=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
TESTS=$SRC/libexec/ember-install-slot/tests
NBTOOLS=${NBTOOLS:-/build/xprod/os-tools/bin}
PORT=${PORT:-2255}
for py in python3 python3.15 python3.14 python3.13 python3.12; do
	command -v "$py" >/dev/null 2>&1 && break
done
PY="$py -IB"
KEY=$WORK/keys/client
SSH="ssh -i $KEY -p $PORT -o StrictHostKeyChecking=no -o UserKnownHostsFile=$WORK/known_hosts \
    -o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR root@127.0.0.1"
umask 022

# release DIR COMMIT GENERATION KERNEL: files that a controller stages.
release()
{
	i=$1
	rm -rf "$WORK/boot"
	mkdir -p "$i" "$WORK/boot/modules"
	cp "$4" "$WORK/boot/netbsd"
	cp "$WORK/bootx64.efi" "$WORK/boot/bootx64.efi"
	# The installed profile predates this optional boot-set module.
	printf 'module fixture\n' >"$WORK/boot/modules/fixture.kmod"
	tar -cJf "$i/boot.tar.xz" -C "$WORK/boot" ./netbsd ./bootx64.efi ./modules/fixture.kmod
	cp "$BASE" "$i/base.tar.xz"
	cp "$SETS/etc.tar.xz" "$i/"
	$PY - "$i" "$2" "$3" <<'PYEOF'
import hashlib, json, sys
d, commit, generation = sys.argv[1], sys.argv[2], int(sys.argv[3])
target = {"arch": "x86_64", "triplet": "x86_64--netbsd", "abi": "netbsd-11", "runtime": "libc++"}
update = {"schema": "emberbsd.os-update.v1", "profile": "adopt-test-amd64", "os_commit": commit,
          "generation": generation, "target": target,
          "sets": {"base": "os-base-test", "etc": "os-etc-test", "boot": "os-boot-test"}}
data = (json.dumps(update, sort_keys=True, indent=2) + "\n").encode()
open(d + "/update.json", "wb").write(data)
plan = {"schema": "emberbsd.install-plan.v1", "profile": "adopt-test-amd64", "target": target,
        "os_generation": generation, "os_commit": commit,
        "os_update_sha256": hashlib.sha256(data).hexdigest(), "packages": []}
open(d + "/plan.json", "wb").write((json.dumps(plan, sort_keys=True, indent=2) + "\n").encode())
PYEOF
	chmod 700 "$i"
}

# other_kernel COMMIT OUT: the same kernel that reports another revision.
other_kernel()
{
	$PY - "$WORK/netbsd" "$2" "$COMMIT" "$1" <<'PYEOF'
import sys
src, dst, old, new = sys.argv[1:5]
data = open(src, "rb").read()
assert old.encode() in data, "the kernel does not record COMMIT"
open(dst, "wb").write(data.replace(old.encode(), new.encode()))
PYEOF
}

image()
{
	mkdir -p "$WORK/keys"
	chmod 700 "$WORK/keys"
	[ -f "$KEY" ] || ssh-keygen -q -t ed25519 -N '' -C adopt-test -f "$KEY"
	t=$WORK/cur
	rm -rf "$t" "$WORK/in" "$WORK/esp" "$WORK/known_hosts" "$WORK/base"
	mkdir -p "$t" "$WORK/in" "$WORK/esp/EFI/BOOT"
	BASE=$SETS/base.tar.xz
	if [ -x "$BIN/ember-update" ]; then
		mkdir "$WORK/base"
		tar -xpJf "$BASE" -C "$WORK/base"
		cp "$BIN/ember-update" "$WORK/base/usr/sbin/ember-update"
		cp "$BIN/ember-install-slot" "$WORK/base/usr/libexec/ember-install-slot"
		BASE=$WORK/base.tar.xz
		tar -cpf - -C "$WORK/base" . | xz -1 >"$BASE"
		rm -rf "$WORK/base"
	fi
	tar -xpJf "$BASE" -C "$t"
	tar -xpJf "$SETS/etc.tar.xz" -C "$t"
	tar -xpJf "$SETS/kern-GENERIC.tar.xz" -C "$t" ./netbsd
	(cd "$t/dev" && sh ./MAKEDEV all >/dev/null 2>&1) || :
	cat >>"$t/etc/rc.conf" <<CONF
rc_configured=YES
hostname=adopt-vm
dhcpcd=YES
sshd=YES
wscons=NO
ntpd=NO
postfix=NO
inetd=NO
ember_update=NO
adopt_local_setting=YES
CONF
	cat >"$t/etc/fstab" <<CONF
NAME=adopt-a	/	ffs	rw	1 1
NAME=EFI	/efi	msdos	rw,noauto,-l	0 0
tmpfs	/tmp	tmpfs	rw,-m=1777,-s=64m
kernfs	/kern	kernfs	rw
ptyfs	/dev/pts	ptyfs	rw
procfs	/proc	procfs	rw,noauto
tmpfs	/var/shm	tmpfs	rw,-m1777,-sram%25
CONF
	sed -i 's|^\(console.*\)off secure|\1on secure|' "$t/etc/ttys"
	{ echo 'PermitRootLogin prohibit-password'; echo 'PasswordAuthentication no'
	  cat "$t/etc/ssh/sshd_config"; } >"$WORK/sshd_config"
	cp "$WORK/sshd_config" "$t/etc/ssh/sshd_config"
	ssh-keygen -q -A -f "$t"
	mkdir -p "$t/root/.ssh" "$t/efi" "$t/var/app/data" "$t/etc/rc.conf.d"
	chmod 700 "$t/root/.ssh"
	cp "$KEY.pub" "$t/root/.ssh/authorized_keys"
	echo adopt-vm >"$t/etc/myname"
	echo "carried data" >"$t/var/app/data/marker"
	echo 'adopt_local=YES' >"$t/etc/rc.conf.d/adopt_local"
	: >"$t/etc/ember-adopt-test"
	echo disposable-adopt-test-v1 >"$t/etc/ember-adopt-test"
	chmod 600 "$t/etc/ember-adopt-test"
	mkdir -p "$t/var/tmp"
	chmod 1777 "$t/var/tmp"

	# The new installer and its helper replace the release copy on A only.
	cp "$BIN/ember-install-slot" "$t/usr/libexec/ember-install-slot"
	cp "$SRC/libexec/ember-install-slot/stage-adopt" "$t/usr/libexec/ember-stage-adopt"
	chmod 555 "$t/usr/libexec/ember-install-slot" "$t/usr/libexec/ember-stage-adopt"
	cp "$TESTS/adopt-guest.sh" "$t/root/adopt-guest.sh"

	# Signed-set stand-ins: the installer takes the same files as a controller stages.
	i=$t/var/adopt-in
	tar -xpJf "$SETS/kern-GENERIC.tar.xz" -C "$WORK" ./netbsd
	cp "$t/usr/mdec/bootx64.efi" "$WORK/bootx64.efi"
	release "$i" "$COMMIT" 1 "$WORK/netbsd"
	printf '#!/bin/sh\nexit 0\n' >"$i/health"
	chmod 755 "$i/health"
	printf 'etc/rc.conf.d\nvar/app\n# comment\n' >"$i/carry"
	# The next release and a local kernel travel to slot B with var/app.
	if [ -x "$BIN/ember-update" ]; then
		next=$(printf '%040d' 0 | tr 0 2)
		local=$(printf '%040d' 0 | tr 0 3)
		other_kernel "$next" "$WORK/netbsd.next"
		release "$t/var/app/next" "$next" 2 "$WORK/netbsd.next"
		mkdir -p "$t/var/app/local"
		other_kernel "$local" "$t/var/app/local/netbsd"
		chmod 700 "$t/var/app/local"
		echo "$COMMIT" >"$t/var/app/commit"
	fi

	# The ESP boots the single root: the release loader and a menu for slot A.
	cp "$t/usr/mdec/bootx64.efi" "$WORK/esp/EFI/BOOT/bootx64.efi"
	printf 'consdev=com0\nmenu=Boot adopt-a:boot NAME=adopt-a:netbsd\ndefault=1\ntimeout=0\n' \
	    >"$WORK/esp/boot.cfg"
	cp "$WORK/esp/boot.cfg" "$t/boot.cfg"
	o=version=2,bsize=32768,fsize=4096,density=16384
	rm -f "$WORK/a.ffs" "$WORK/esp.img" "$WORK/disk.img"
	"$NBTOOLS/nbmakefs" -t ffs -B le -s 2g -o $o "$WORK/a.ffs" "$t" >"$WORK/makefs.log" 2>&1
	"$NBTOOLS/nbmakefs" -t msdos -o fat_type=32 -s 128m "$WORK/esp.img" "$WORK/esp" >>"$WORK/makefs.log" 2>&1
	dd if=/dev/null of="$WORK/disk.img" bs=1m seek=6700 2>/dev/null
	gpt create "$WORK/disk.img"
	gpt add -a 1m -s 128m -t efi -l EFI "$WORK/disk.img" >/dev/null
	gpt add -a 1m -s 256m -t swap -l adopt-swap "$WORK/disk.img" >/dev/null
	gpt add -a 1m -s 2g -t ffs -l adopt-a "$WORK/disk.img" >/dev/null
	part_start()
	{
		gpt show "$WORK/disk.img" | awk -v i="$1" '$3 == i && $4 == "GPT" { print $1 }'
	}
	dd if="$WORK/esp.img" of="$WORK/disk.img" bs=1m seek=$(($(part_start 1) / 2048)) \
	    conv=notrunc,sparse 2>/dev/null
	dd if="$WORK/a.ffs" of="$WORK/disk.img" bs=1m seek=$(($(part_start 3) / 2048)) \
	    conv=notrunc,sparse 2>/dev/null
	cp /usr/pkg/share/qemu/edk2-i386-vars.fd "$WORK/vars.fd"
	rm -rf "$t" "$WORK/a.ffs" "$WORK/esp.img" "$WORK/esp" "$WORK/boot"
	rm -f "$WORK/netbsd" "$WORK/netbsd.next" "$WORK/bootx64.efi" "$WORK/base.tar.xz"
	gpt show -l "$WORK/disk.img"
	echo IMAGE-READY
}

start()
{
	rm -f "$WORK/mon.sock"
	nice -n 10 qemu-system-x86_64 -machine q35 -accel tcg,thread=multi \
	    -cpu max,vendor=GenuineIntel -smp 2 -m 2G \
	    -smbios 'type=1,manufacturer=EmberTest,product=adopt-vm' \
	    -display none -vga std \
	    -serial file:"$WORK/serial.log" \
	    -monitor unix:"$WORK/mon.sock",server,nowait \
	    -drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/pkg/share/qemu/edk2-x86_64-code.fd \
	    -drive if=pflash,format=raw,unit=1,file="$WORK/vars.fd" \
	    -drive if=none,id=d0,format=raw,file="$WORK/disk.img" \
	    -device nvme,drive=d0,serial=adopttest \
	    -object rng-random,id=rng0,filename=/dev/urandom -device virtio-rng-pci,rng=rng0 \
	    -nic user,model=rtl8139,hostfwd=tcp:127.0.0.1:$PORT-:22 \
	    -pidfile "$WORK/qemu.pid" -daemonize
	echo "started pid $(cat "$WORK/qemu.pid")"
}

stop()
{
	if [ -f "$WORK/qemu.pid" ]; then
		kill "$(cat "$WORK/qemu.pid")" 2>/dev/null || :
		rm -f "$WORK/qemu.pid"
	fi
}

# Wait until SSH answers and the boot time differs from $1.
wait_up()
{
	i=0
	while [ $i -lt 150 ]; do
		now=$($SSH '/sbin/sysctl -n kern.boottime' 2>/dev/null || :)
		if [ -n "$now" ] && [ "$now" != "${1-}" ]; then
			return 0
		fi
		sleep 6
		i=$((i + 1))
	done
	echo "guest did not come up" >&2
	return 1
}

guest()
{
	$SSH "cat > /root/adopt-guest.sh" <"$TESTS/adopt-guest.sh"
	$SSH "sh /root/adopt-guest.sh $1"
}

reboot_guest()
{
	old=$($SSH '/sbin/sysctl -n kern.boottime')
	$SSH '/sbin/shutdown -r now' >/dev/null 2>&1 || :
	sleep 20
	wait_up "$old"
}

# Cut the power while the guest prepares the other slot.
cut_power()
{
	i=0
	until $SSH "/sbin/mount | grep -q ' on /var/tmp/ember-slot\..*/root '"; do
		i=$((i + 1))
		[ $i -lt 100 ] || { echo "the installation did not start" >&2; return 1; }
		sleep 3
	done
	sleep "${CUT_DELAY:-30}"
	$SSH "/sbin/mount | grep -q ' on /var/tmp/ember-slot\..*/root '" ||
	    { echo "the installation ended before the cut; lower CUT_DELAY" >&2; return 1; }
	kill -9 "$(cat "$WORK/qemu.pid")"
	rm -f "$WORK/qemu.pid"
	echo POWER-CUT
	sleep 5
}

# From a confirmed slot B.
revision()
{
	guest rev_update
	reboot_guest
	guest rev_updated
	reboot_guest
	guest rev_rolled_back
	reboot_guest
	guest rev_mismatch
	cut_power
	start
	wait_up ""
	guest rev_after_cut
}

case ${1-} in
image) image ;;
start) start; wait_up "" ;;
stop) stop ;;
guest) guest "$2" ;;
reboot) reboot_guest ;;
cut) cut_power ;;
revision)
	test -x "$BIN/ember-update"
	image
	start
	wait_up ""
	guest pre
	guest adopt
	reboot_guest
	guest trial
	revision
	stop
	echo REVISION-VM-OK
	;;
all)
	image
	start
	wait_up ""
	guest pre
	guest adopt
	reboot_guest
	guest trial
	reboot_guest
	guest final
	stop
	echo ADOPT-VM-OK
	;;
*) echo "usage: $0 image|start|stop|guest STAGE|reboot|all" >&2; exit 2 ;;
esac
