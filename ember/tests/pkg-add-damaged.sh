#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
#
# A damaged or short signed package must end with an ordinary error.  It must
# not crash the tools or change the package database.
#
# usage: pkg-add-damaged.sh [PKG_ADD PKG_ADMIN PKG_INFO]
#
# Runs on EmberBSD.  It uses only its own temporary directory, keys, database
# and prefix.  pkg_add uses the installed pkg_create and pkg_delete.

set -eu
PKG_ADD=${1:-/usr/sbin/pkg_add}
PKG_ADMIN=${2:-/usr/sbin/pkg_admin}
PKG_INFO=${3:-/usr/sbin/pkg_info}

W=$(mktemp -d "${TMPDIR:-/tmp}/pkg-damaged.XXXXXX")
trap 'rm -rf "$W"' EXIT
mkdir "$W/run" "$W/stage"
cd "$W"
ulimit -c unlimited 2>/dev/null || true
failures=0

check() {
	if [ "$1" = 0 ]; then
		echo "ok: $2"
	else
		echo "FAIL: $2"
		failures=$((failures + 1))
	fi
}

# A trusted signer and a signer from an unknown authority.
# A base system without /etc/openssl/openssl.cnf is enough.
printf '[req]\ndistinguished_name=dn\n[dn]\n' >openssl.cnf
OPENSSL_CONF="$W/openssl.cnf"
export OPENSSL_CONF
printf '[ca]\nbasicConstraints=critical,CA:TRUE\n[sign]\nbasicConstraints=CA:FALSE\nextendedKeyUsage=codeSigning,emailProtection\n' >ext.cnf
for ca in trusted other; do
	openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=$ca test root" \
	    -addext basicConstraints=critical,CA:TRUE \
	    -keyout $ca-ca.key -out $ca-ca.pem >>openssl.log 2>&1
	openssl req -newkey rsa:2048 -nodes -subj "/CN=$ca test signer" \
	    -keyout $ca.key -out $ca.csr >>openssl.log 2>&1
	openssl x509 -req -in $ca.csr -CA $ca-ca.pem -CAkey $ca-ca.key -CAcreateserial \
	    -days 2 -extfile ext.cnf -extensions sign -out $ca.pem >>openssl.log 2>&1
done
printf 'VERIFIED_INSTALLATION=always\nCERTIFICATE_ANCHOR_PKGS=%s\n' "$W/trusted-ca.pem" >conf

# Two versions.  The data does not compress, so it spans several 64 KiB
# blocks.  The script records each run.
printf 'OPSYS=%s\nMACHINE_ARCH=%s\nOS_VERSION=%s\n' \
    "$(uname -s)" "$(uname -p)" "$(uname -r)" >build-info
echo 'damaged package test' >comment
printf '#!/bin/sh\necho "$1 $2" >>%s/scripts-ran\n' "$W" >install.sh
for v in 1 2; do
	rm -rf stage/*
	echo "version $v" >stage/small
	dd if=/dev/urandom of=stage/big bs=1024 count=400 2>/dev/null
	printf '@name dmg-%s.0\n@cwd %s\nbig\nsmall\n' $v "$W/prefix" >plist
	pkg_create -B build-info -c comment -d comment -f plist -i install.sh \
	    -I "$W/prefix" -p "$W/stage" dmg-$v.0.tgz
	"$PKG_ADMIN" x509-sign-package dmg-$v.0.tgz signed-$v.tgz trusted.key trusted.pem
done
"$PKG_ADMIN" x509-sign-package dmg-2.0.tgz foreign.tgz other.key other.pem

# The inner package is the last member of the signed archive.
inner=$(($(stat -f %z dmg-2.0.tgz)))
total=$(($(stat -f %z signed-2.tgz)))
start=$((total - inner))
dd if=signed-2.tgz bs=1 skip=$start 2>/dev/null | cmp -s - dmg-2.0.tgz || start=$((start - 1))
dd if=signed-2.tgz bs=1 skip=$start count=$inner 2>/dev/null | cmp -s - dmg-2.0.tgz

flip() {	# flip FILE OFFSET
	old=$(dd if="$1" bs=1 skip="$2" count=1 2>/dev/null | od -An -tu1 | tr -d ' ')
	if [ "$old" = 0 ]; then new='\001'; else new='\000'; fi
	printf "$new" | dd of="$1" bs=1 seek="$2" conv=notrunc 2>/dev/null
}
cp signed-2.tgz first.tgz;  flip first.tgz $((start + 1000))
cp signed-2.tgz middle.tgz; flip middle.tgz $((start + inner / 2))
dd if=signed-2.tgz of=cut-first.tgz bs=1 count=$((start + 1000)) 2>/dev/null
dd if=signed-2.tgz of=cut-middle.tgz bs=1 count=$((start + inner / 2)) 2>/dev/null
dd if=signed-2.tgz of=cut-header.tgz bs=1 count=200 2>/dev/null
damaged='first middle cut-first cut-middle cut-header'

add() {		# add ARGUMENT... ; sets rc
	rc=0
	(cd run && PKG_DBDIR="$W/db" "$PKG_ADD" -C "$W/conf" -K "$W/db" "$@" \
	    >"$W/add.log" 2>&1) || rc=$?
}

state() {	# all that an installation can change
	{
		find db prefix -mindepth 1 2>/dev/null || true
		[ ! -e scripts-ran ] || echo scripts-ran
	} | sort |
	while read -r f; do
		if [ -f "$f" ] && [ ! -h "$f" ]; then
			printf '%s %s\n' "$f" "$(cksum <"$f")"
		else
			echo "$f"
		fi
	done
}

refused() {	# refused NAME: an ordinary error, a message and no core
	# The shell reports a signal as 128 plus its number.  pkg_info uses
	# exit status 255 for an ordinary error.
	[ $rc -gt 0 ] && { [ $rc -lt 128 ] || [ $rc = 255 ]; } &&
	    [ -s add.log ] && ! ls run/*.core >/dev/null 2>&1
	check $? "$1: ordinary error (exit $rc), message, no core"
	rm -f run/*.core
}

for kind in $damaged; do
	rm -rf db prefix scripts-ran
	state >before
	add "$W/$kind.tgz"
	refused "$kind, new installation"
	state >after
	rc=0; cmp -s before after || rc=1
	check $rc "$kind, new installation: nothing changed"

	rm -rf db prefix scripts-ran
	add "$W/signed-1.tgz"
	[ $rc = 0 ] || { cat add.log; exit 1; }
	state >before
	add -U "$W/$kind.tgz"
	refused "$kind, upgrade"
	state >after
	rc=0; cmp -s before after || rc=1
	check $rc "$kind, upgrade: the old version stays"
done

# The signature rule is not weaker, and good packages still install.
rm -rf db prefix scripts-ran
add "$W/foreign.tgz"
refused "unknown signer"
rc=0; [ ! -e prefix/small ] || rc=1
check $rc "unknown signer: nothing installed"
add "$W/signed-1.tgz"
[ $rc = 0 ] && [ "$(cat prefix/small)" = 'version 1' ] || rc=1
check $rc "intact package installs"
add -U "$W/signed-2.tgz"
[ $rc = 0 ] && [ "$(cat prefix/small)" = 'version 2' ] || rc=1
check $rc "intact package upgrades"

# A package found by name in a local PKG_PATH, and a dependency, have a
# file: name.  The directory name checks that the name converts back.
repo="$W/local re+po"
mkdir "$repo"
by_name() {	# by_name ARGUMENT... ; sets rc
	rc=0
	(cd run && PKG_PATH="$repo" PKG_DBDIR="$W/db" "$PKG_ADD" -C "$W/conf" \
	    -K "$W/db" "$@" >"$W/add.log" 2>&1) || rc=$?
}
for kind in middle cut-middle; do
	rm -rf db prefix scripts-ran
	cp signed-1.tgz "$repo/dmg-1.0.tgz"
	rm -f "$repo/dmg-2.0.tgz"
	by_name dmg
	rc_old=$rc
	[ $rc_old = 0 ] || { cat add.log; exit 1; }
	cp $kind.tgz "$repo/dmg-2.0.tgz"
	state >before
	by_name -U dmg
	refused "$kind, upgrade by name"
	state >after
	rc=0; cmp -s before after || rc=1
	check $rc "$kind, upgrade by name: the old version stays"
done
rm -rf db prefix scripts-ran
cp signed-2.tgz "$repo/dmg-2.0.tgz"
by_name dmg
[ $rc = 0 ] && [ "$(cat prefix/small)" = 'version 2' ] || rc=1
check $rc "intact package installs by name"

# A damaged dependency stops the package that needs it.
rm -rf stage/*
echo app >stage/app
printf '@name app-1.0\n@pkgdep dmg>=2.0\n@cwd %s\napp\n' "$W/prefix" >plist
pkg_create -B build-info -c comment -d comment -f plist \
    -I "$W/prefix" -p "$W/stage" app-1.0.tgz
"$PKG_ADMIN" x509-sign-package app-1.0.tgz "$repo/app-1.0.tgz" trusted.key trusted.pem
rm -rf db prefix scripts-ran
cp middle.tgz "$repo/dmg-2.0.tgz"
state >before
by_name app
refused "damaged dependency"
state >after
rc=0; cmp -s before after || rc=1
check $rc "damaged dependency: nothing changed"
cp signed-2.tgz "$repo/dmg-2.0.tgz"
by_name app
[ $rc = 0 ] && [ "$(cat prefix/app)" = app ] &&
    [ "$(cat prefix/small)" = 'version 2' ] || rc=1
check $rc "intact dependency installs"

# A package on a pipe is read once, as before.
rm -rf db prefix scripts-ran
rc=0
cat signed-2.tgz | (cd run && PKG_DBDIR="$W/db" "$PKG_ADD" -C "$W/conf" \
    -K "$W/db" /dev/stdin >"$W/add.log" 2>&1) || rc=$?
[ $rc = 0 ] && [ "$(cat prefix/small)" = 'version 2' ] || rc=1
check $rc "intact package installs from a pipe"

# The other readers of a signed package.
for kind in first cut-first; do
	rc=0
	(cd run && "$PKG_INFO" "$W/$kind.tgz" >"$W/add.log" 2>&1) || rc=$?
	refused "pkg_info $kind"
done
for kind in $damaged; do
	rc=0
	(cd run && "$PKG_ADMIN" -C "$W/conf" check-signature "$W/$kind.tgz" \
	    >"$W/add.log" 2>&1) || rc=$?
	refused "pkg_admin check-signature $kind"
done

[ $failures = 0 ] || { echo "$failures checks failed"; exit 1; }
echo 'pkg-add-damaged: all checks passed'
