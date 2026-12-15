#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Native integration test. Run as root only in a disposable x86-64 QEMU guest.
# Boot confirmed A with the stock EFI loader. Use FFS roots ab-system-a and
# ab-system-b, an FFSv2ea wedge ab-shared at /data, and null mounts from
# /data/pkg and /data/home. The active profile must be vm-shared-ab. Use the
# installed installer and both stage helpers from the build under test.
# On a confirmed disposable guest only, create the opt-in file with:
#   install -m 600 /dev/null /etc/ember-shared-packages-test
#   echo disposable-shared-packages-test-v1 >/etc/ember-shared-packages-test
# The checks write an alternate package tree, local test CA, and sentinels.
# Discard the guest overlay after testing. No network or physical disk is needed.
set -eu
set -o pipefail
PATH=/sbin:/usr/sbin:/bin:/usr/bin
LC_ALL=C
OPENSSL_CONF=/dev/null
export PATH LC_ALL OPENSSL_CONF
umask 077

test "$#" -eq 0
test "$(id -u)" -eq 0
test "$(uname -p)" = x86_64
sysctl -n machdep.dmi.system-product | grep -Eq '^Standard PC \(Q35'
opt_in=/etc/ember-shared-packages-test
test -f "$opt_in"
test ! -L "$opt_in"
test "$(stat -f '%u:%Lp:%l' "$opt_in")" = 0:600:1
test "$(cat "$opt_in")" = disposable-shared-packages-test-v1
mounts=$(mount)
printf '%s\n' "$mounts" | grep -E '^/data/pkg on /usr/pkg type null'
printf '%s\n' "$mounts" | grep -E '^/data/home on /home type null'
rootdev=$(printf '%s\n' "$mounts" | awk '$3=="/" && $5=="ffs" {print $1;n++} END {exit !(n==1)}')
datadev=$(printf '%s\n' "$mounts" | awk '$3=="/data" && $5=="ffs" {print $1;n++} END {exit !(n==1)}')
for dev in "$rootdev" "$datadev"; do
    printf '%s\n' "$dev" | grep -Eq '^/dev/dk[0-9]+$'
done
dkctl "${rootdev##*/}" getwedgeinfo | grep -Fx "${rootdev##*/} at ld0: ab-system-a"
dkctl "${datadev##*/}" getwedgeinfo | grep -Fx "${datadev##*/} at ld0: ab-shared"
dumpfs -s "/dev/r${datadev##*/}" | grep -Eq '^format[[:space:]]+FFSv2ea([[:space:]]|$)'
for path in /data/.ember-package-state /data/pkg.alt /data/foreign-proof /fixture-input \
    /usr/pkg/ember-shared-test /usr/pkg/ember-shared-test-link /home/ember-shared-test; do
    test ! -e "$path"
    test ! -L "$path"
done

stage=/usr/libexec/ember-stage-packages
installer=/usr/libexec/ember-install-slot
status=$(/usr/libexec/ember-os-slot status)
printf '%s\n' "$status"
printf '%s\n' "$status" | grep -Eq '"running"[[:space:]]*:[[:space:]]*"A"'

work=$(mktemp -d /var/run/ember-slot.XXXXXXXX)
root=$work/root
mkdir "$root"
b=$(dkctl ld0 listwedges | awk '$2=="ab-system-b," {sub(":$","",$1);print $1;n++} END{exit !(n==1)}')
mount -t ffs "/dev/$b" "$root"
trap 'umount "$root"' EXIT
chown root:wheel "$root/usr" "$root/usr/pkg" "$root/etc" "$root/etc/openssl"
printf '%s\n' home > "$root/home/hidden"
printf '%s\n' data > "$root/data/hidden"
printf '%s\n' pkg > "$root/usr/pkg/hidden"
printf '%s\n' 'configuration sentinel' > "$root/etc/ab-snapshot-probe"
paths=$(/usr/libexec/ember-stage-ffs snapshot-paths "$root" shared | tr '\000' '\n')
for path in ./home ./data ./usr/pkg ./etc/ab-snapshot-probe; do
    printf '%s\n' "$paths" | grep -Fx "$path"
done
if printf '%s\n' "$paths" | grep -E '^\./(home|data|usr/pkg)/'; then exit 1; fi
echo AB_SHARED_PATHS_PASS

mkdir -p /fixture-input/packages "$work/sign/payload/bin"
mkdir -m 700 /data/.ember-package-state
printf '%s\n' ember-package-state-v1 >/data/.ember-package-state/format.next
printf '%s\n' 'live package sentinel' >/usr/pkg/ember-shared-test
setextattr -q user stage-proof retained /usr/pkg/ember-shared-test
ln /usr/pkg/ember-shared-test /usr/pkg/ember-shared-test-link
printf '%s\n' 'shared home sentinel' >/home/ember-shared-test
before_home=$(sha256 -q /home/ember-shared-test)
install -m 0555 /bin/echo "$work/sign/payload/bin/ember-fixture"
cd "$work/sign"
mkdir -p payload/share/ember-fixture/qml
# Use a static reader so this check is independent of the guest loader.
install -m 0555 /rescue/cat payload/share/ember-fixture/qml/cat
install -m 0644 /etc/release payload/share/ember-fixture/qml/data
printf '%s\n' bin/ember-fixture share/ember-fixture/qml/cat share/ember-fixture/qml/data > PLIST
printf '%s\n' "OPSYS=$(uname -s)" "OS_VERSION=$(uname -r)" "MACHINE_ARCH=$(uname -p)" > BUILD_INFO
pkg_create -B BUILD_INFO -c '-Signed update probe' -d '-Signed update probe' -f PLIST \
    -p "$work/sign/payload" -I /usr/pkg unsigned-fixture-1.0.tgz
openssl req -x509 -new -newkey rsa:2048 -nodes -days 2 -subj '/CN=Isolated QEMU package fixture CA' \
    -addext 'basicConstraints=critical,CA:TRUE' -addext 'keyUsage=critical,keyCertSign,cRLSign' \
    -keyout ca.key -out ca.pem 2>ca.log
openssl req -new -newkey rsa:2048 -nodes -subj '/CN=Isolated QEMU package fixture signer' \
    -keyout signer.key -out signer.csr 2>signer.log
printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'keyUsage=critical,digitalSignature' \
    'extendedKeyUsage=codeSigning,emailProtection' > leaf.ext
openssl x509 -req -in signer.csr -CA ca.pem -CAkey ca.key -set_serial 7 -days 2 -extfile leaf.ext -out signer.pem
install -m 0644 ca.pem "$root/etc/openssl/emberbsd-release-root.pem"
archive=/fixture-input/packages/unsigned-fixture-1.0.tgz
pkg_admin x509-sign-package unsigned-fixture-1.0.tgz "$archive" signer.key signer.pem
hash=$(sha256 -q "$archive")
size=$(stat -f %z "$archive")
make_plan()
{
    cat >/fixture-input/plan.json <<JSON
{
  "schema": "emberbsd.install-plan.v1",
  "profile": "vm-shared-ab",
  "target": {"arch": "amd64", "triplet": "x86_64--netbsd", "abi": "netbsd-11", "runtime": "libc++"},
  "os_generation": 0,
  "os_commit": null,
  "os_update_sha256": null,
  "packages": [{"name": "unsigned-fixture-1.0", "size": $size, "sha256": "$1", "manual": true}]
}
JSON
}
make_plan "$hash"

# The regular entry point must reject preparation without the watchdog even when B is unmounted.
umount "$root"
if "$installer" prepare B /fixture-input >"$work/guard.log" 2>&1; then exit 1; fi
grep -F 'firmware has no matching watchdog handoff' "$work/guard.log"
echo AB_WATCHDOG_GUARD_PASS
mount -t ffs "/dev/$b" "$root"

# The harness owns the inactive mount and calls the helper below the hardware guard.
mkdir /data/pkg.alt
printf '%s\n' foreign >/data/pkg.alt/untouched
if "$stage" /data/pkg "$root" prepare B /fixture-input >"$work/foreign.log" 2>&1; then exit 1; fi
grep -F 'cannot establish ownership' "$work/foreign.log"
grep -Fx foreign /data/pkg.alt/untouched
test "$(cat /data/.ember-package-state/format)" = ember-package-state-v1
test ! -e /data/.ember-package-state/format.next
mv /data/pkg.alt /data/foreign-proof
echo AB_FOREIGN_ALT_PASS

# Corrupt only the expected digest, so real C checks the archive and aborts inside the candidate mount.
make_plan 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
if "$stage" /data/pkg "$root" prepare B /fixture-input >"$work/bad.log" 2>&1; then exit 1; fi
grep -F 'package differs from verified plan' "$work/bad.log"
if mount | grep -Fq " on $root/usr/pkg "; then exit 1; fi
grep -Fx 'live package sentinel' /usr/pkg/ember-shared-test
test ! -e /usr/pkg/bin/ember-fixture
echo AB_REJECTED_HASH_CLEANUP_PASS

# Reclaim an owned alternate without changing a multiply linked home inode.
chflags nodump /data/home/ember-shared-test
home_flags=$(stat -f %f /data/home/ember-shared-test)
ln /data/home/ember-shared-test /data/pkg.alt/cross-tree-link
make_plan "$hash"
"$stage" /data/pkg "$root" prepare B /fixture-input
if mount | grep -Fq " on $root/usr/pkg "; then exit 1; fi
test ! -e /usr/pkg/bin/ember-fixture
test -s /data/pkg.alt/pkgdb/unsigned-fixture-1.0/+CONTENTS
pkg_info -K /data/pkg.alt/pkgdb -e unsigned-fixture-1.0
/data/pkg.alt/bin/ember-fixture 'signed fixture executed'
# pkg_add creates implicit parent directories under the installer's mask.
fixture=/data/pkg.alt/share/ember-fixture/qml
mode=$(stat -f %Lp "$fixture")
echo "AB_PACKAGE_DIRECTORY_MODE=$mode"
test "$mode" = 755
chroot -u nobody -g nobody -G nobody / "$fixture/cat" "$fixture/data" | cmp - /etc/release
test "$(stat -f %i /data/pkg.alt/ember-shared-test)" = "$(stat -f %i /data/pkg.alt/ember-shared-test-link)"
test "$(getextattr -q user stage-proof /data/pkg.alt/ember-shared-test)" = retained
test "$(getextattr -q user stage-proof /usr/pkg/ember-shared-test)" = retained
test "$(sha256 -q /home/ember-shared-test)" = "$before_home"
test "$(stat -f %f /data/home/ember-shared-test)" = "$home_flags"
test "$(stat -f %l /data/home/ember-shared-test)" = 1
test ! -e /data/pkg.alt/cross-tree-link
dkctl "${datadev##*/}" synccache force
echo AB_TEST_DISK_CACHE_FLUSH_PASS
test "$(cat /boot/EFI/EmberBSD/osgood.dat)" = A
test "$(cat /boot/EFI/EmberBSD/osnext.dat)" = -
cd /
umount "$root"
trap - EXIT
echo AB_SIGNED_POPULATE_PASS
