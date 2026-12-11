#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Native integration test. Use the disposable x86-64 QEMU layout and opt-in
# file documented in shared-packages.sh. This test reformats the B test root.
# The host should discard the guest overlay after the test.
set -eu
set -o pipefail
PATH=/sbin:/usr/sbin:/bin:/usr/bin
LC_ALL=C
export PATH LC_ALL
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

before_status=$(/usr/libexec/ember-os-slot status)
printf '%s\n' "$before_status" | grep -Eq '"confirmed"[[:space:]]*:[[:space:]]*"A"'

wedges=$(dkctl ld0 listwedges)
part()
{
    printf '%s\n' "$wedges" | awk -v label="$1," '$2==label {sub(/:$/,"",$1);print $1;n++} END{exit !(n==1)}'
}
a=$(part ab-system-a)
b=$(part ab-system-b)
data=$(part ab-shared)
test "$(df -P / | awk 'NR==2 {print $1}')" = "/dev/$a"
test "$(df -P /data | awk 'NR==2 {print $1}')" = "/dev/$data"
test "$a" != "$b"
test "$b" != "$data"
dkctl "$b" getwedgeinfo | grep -Fx "$b at ld0: ab-system-b"
dkctl "$b" getwedgeinfo | grep -Fx "$b: 33554432 blocks at 33687552, type: ffs"
if mount | grep -F "/dev/$b on "; then exit 1; fi
umount /home
umount /usr/pkg
umount /data
for mountpoint in data usr/pkg home; do
    printf '%s\n' "hidden root A file in $mountpoint" > "/$mountpoint/stage-ffs-hidden"
done
mount /data
mount /usr/pkg
mount /home
printf '%s\n' 'Copied from root A by stage-ffs' >/etc/stage-ffs-shared-proof
setextattr -q user stage-proof retained /etc/stage-ffs-shared-proof
test "$(getextattr -q user stage-proof /etc/stage-ffs-shared-proof)" = retained
proof=$(mktemp -d /var/tmp/shared-ffs-test.XXXXXXXX)
export proof
mtree -cnx -k type,uid,gid,mode,flags,link,nlink,sha256digest -p /data >"$proof/data.before"

# The real public prepare path keeps its hardware reset guard. An independent
# callback checks the staged tree without requesting a boot trial.
installer=/usr/libexec/ember-install-slot
test ! -e "$installer.native-test"
mv "$installer" "$installer.native-test"
check=
cleanup()
{
    status=$?
    trap - EXIT
    if [ -n "$check" ]; then umount "$check" || :; fi
    mv -f "$installer.native-test" "$installer"
    exit "$status"
}
trap cleanup EXIT
cat >"$installer" <<'CALLBACK'
#!/bin/sh
set -eu
case "$1" in
    delta)
        # A snapshot must expose the node without opening the live device.
        test -c "$3/snapshot/dev/null"
        cat /dev/null >/dev/null
        if cat "$3/snapshot/dev/null" >/dev/null 2>&1; then
            echo 'The snapshot permits device access' >&2
            exit 1
        fi
        touch "$proof/nodev"
        echo AB_STAGE_FFS_DELTA_FALLBACK
        exit 3 ;;
    populate)
        test "$#" -eq 5
        test "$3:$4" = prepare:B
        case "$2" in /var/run/ember-slot.????????/root) ;; *) exit 1 ;; esac
        for point in data usr/pkg home; do
            test -d "$2/$point"
            test -z "$(ls -A "$2/$point")"
        done
        grep -Fx 'Copied from root A by stage-ffs' "$2/etc/stage-ffs-shared-proof"
        echo AB_STAGE_FFS_CALLBACK_PASS ;;
    *) exit 1 ;;
esac
CALLBACK
chmod 0555 "$installer"

extattrs=0
for method in full packages; do
    work=$(mktemp -d /var/run/ember-slot.XXXXXXXX)
    /usr/libexec/ember-stage-ffs "$work" "/dev/$b" "$method" prepare B "$proof" shared
    if [ "$method" = packages ]; then
        test -f "$proof/nodev"
        echo AB_STAGE_FFS_NODEV_PASS
    fi
    test ! -e "$work"
    fss=$(fssconfig -l)
    printf '%s\n' "$fss" | awk '$0 !~ /^fss[0-9]+: not in use$/ {exit 1}'
    dumpfs -s "/dev/r$b" | grep -E '^format[[:space:]]+FFSv2ea([[:space:]]|$)'
    printf 'AB_STAGE_FFS_FORMAT_PASS %s\n' "$method"
    dest=$(mktemp -d /var/tmp/shared-ffs-root.XXXXXXXX)
    mount -r -t ffs "/dev/$b" "$dest"
    check=$dest
    for point in data usr/pkg home; do
        test -d "$check/$point"
        test -z "$(ls -A "$check/$point")"
    done
    cmp /etc/stage-ffs-shared-proof "$check/etc/stage-ffs-shared-proof"
    test -c "$check/dev/null"
    test "$(stat -f '%r:%p:%u:%g' "$check/dev/null")" = "$(stat -f '%r:%p:%u:%g' /dev/null)"
    if [ "$(getextattr -q user stage-proof "$check/etc/stage-ffs-shared-proof")" = retained ]; then
        printf 'AB_STAGE_FFS_EXTATTR_PASS %s\n' "$method"
    else
        printf 'AB_STAGE_FFS_EXTATTR_MISSING %s\n' "$method" >&2
        extattrs=1
    fi
    umount "$check"
    check=
done
mtree -cnx -k type,uid,gid,mode,flags,link,nlink,sha256digest -p /data >"$proof/data.after"
cmp "$proof/data.before" "$proof/data.after"
test "$(/usr/libexec/ember-os-slot status)" = "$before_status"
echo AB_STAGE_FFS_SHARED_DATA_PASS
test "$extattrs" = 0
