#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
#
# Four limits of pkg_add:
#  - An update whose new dependency cannot be installed keeps the old version.
#  - A package that does not match its packing list is refused.
#  - A package whose size is a multiple of the 64 KiB block can be signed and
#    installed.
#  - A hash file that ends inside the package name is refused.
#
# usage: pkg-add-edges.sh [PKG_ADD PKG_ADMIN PKG_INFO]
#
# Runs on EmberBSD.  It uses only its own temporary directory, keys, database
# and prefix.  pkg_add uses the installed pkg_create and pkg_delete.

set -eu
PKG_ADD=${1:-/usr/sbin/pkg_add}
PKG_ADMIN=${2:-/usr/sbin/pkg_admin}
PKG_INFO=${3:-/usr/sbin/pkg_info}

W=$(mktemp -d "${TMPDIR:-/tmp}/pkg-edges.XXXXXX")
trap 'rm -rf "$W"' EXIT
mkdir "$W/run" "$W/repo"
cd "$W"
ulimit -c unlimited 2>/dev/null || true
failures=0

check() {
	if [ "$1" = 0 ]; then
		echo "ok: $2"
	else
		echo "FAIL: $2"
		sed 's/^/    /' add.log
		failures=$((failures + 1))
	fi
}

printf 'OPSYS=%s\nMACHINE_ARCH=%s\nOS_VERSION=%s\n' \
    "$(uname -s)" "$(uname -p)" "$(uname -r)" >build-info
echo 'pkg_add edge test' >comment
echo 'VERIFIED_INSTALLATION=never' >conf

mkpkg() {	# mkpkg NAME FILES [DEPENDENCY...] ; the package goes to repo/
	name=$1; files=$2; shift 2
	rm -rf stage
	mkdir stage
	{
		echo "@name $name"
		for dep; do echo "@pkgdep $dep"; done
		echo "@cwd $W/prefix"
		for f in $files; do
			echo "$name" >stage/$f
			echo "$f"
		done
	} >plist
	pkg_create -B build-info -c comment -d comment -f plist \
	    -I "$W/prefix" -p "$W/stage" "$name.tgz"
	mv "$name.tgz" repo/
}

add() {		# add ARGUMENT... ; sets rc
	rc=0
	(cd run && PKG_PATH="$W/repo" PKG_DBDIR="$W/db" timeout 60 "$PKG_ADD" \
	    -C "$W/conf" -K "$W/db" "$@" >"$W/add.log" 2>&1) || rc=$?
}

must() {	# must ARGUMENT... : a step that only prepares a case
	add "$@"
	[ $rc = 0 ] || { cat add.log; exit 1; }
}

reset() {
	rm -rf db prefix repo
	mkdir repo
}

state() {	# all that an installation can change
	{
		find db prefix -mindepth 1 2>/dev/null || true
	} | sort |
	while read -r f; do
		if [ -f "$f" ] && [ ! -h "$f" ]; then
			printf '%s %s\n' "$f" "$(cksum <"$f")"
		else
			echo "$f"
		fi
	done
}

ordinary() {	# an ordinary error, a message and no core
	[ $rc -gt 0 ] && [ $rc != 124 ] &&
	    { [ $rc -lt 128 ] || [ $rc = 255 ]; } &&
	    [ -s add.log ] && ! ls run/*.core >/dev/null 2>&1
}

installed() {	# installed NAME...
	for n; do
		[ -f "db/$n/+CONTENTS" ] || return 1
	done
}

keeps() {	# keeps NAME : the update of foo is refused, nothing changes
	state >before
	add -u foo
	state >after
	ok=0
	ordinary || ok=1
	check $ok "$1: ordinary error (exit $rc)"
	ok=0
	installed foo-1.0 && cmp -s before after || ok=1
	check $ok "$1: the old version stays, nothing changed"
	rm -f run/*.core
}

updates() {	# updates NAME PACKAGE... : the update of foo succeeds
	what=$1; shift
	add -u foo
	ok=0
	[ $rc = 0 ] && installed "$@" || ok=1
	check $ok "$what: update succeeds (exit $rc)"
	rm -f run/*.core
}

reset
mkpkg foo-1.0 a; must foo
mkpkg foo-2.0 a 'nothere>=1'
keeps 'missing dependency'

reset
mkpkg foo-1.0 a; must foo
mkpkg foo-2.0 a 'mid>=1'
mkpkg mid-1.0 m 'nothere>=1'
keeps 'missing dependency of a dependency'

reset
mkpkg bar-1.0 b
mkpkg baz-1.0 z 'bar<2'
mkpkg foo-1.0 a 'bar<2'
must foo; must baz
mkpkg bar-2.0 b
mkpkg foo-2.0 a 'bar>=2'
keeps 'another package holds the old dependency'

reset
mkpkg bar-1.0 b
mkpkg foo-1.0 a 'bar<2'
must foo
mkpkg bar-2.0 b
mkpkg foo-2.0 a 'bar>=2'
updates 'only the old version holds the old dependency' foo-2.0 bar-2.0

reset
mkpkg bar-1.0 b
mkpkg qux-1.0 q 'bar<2'
mkpkg foo-1.0 a 'qux<2'
must foo
mkpkg bar-2.0 b
mkpkg qux-2.0 q 'bar>=2'
mkpkg foo-2.0 a 'qux>=2' 'bar>=2'
updates 'a chain of new dependencies' foo-2.0 qux-2.0 bar-2.0

# The newest lib is broken, but an earlier dependency settles for lib 1.
reset
mkpkg foo-1.0 a; must foo
mkpkg lib-1.0 l
mkpkg lib-2.0 l 'nothere>=1'
mkpkg mid-1.0 m 'lib>=1'
mkpkg foo-2.0 a 'lib>=1<2' 'mid>=1'
updates 'a dependency that an earlier one satisfies' foo-2.0 mid-1.0 lib-1.0

reset
mkpkg foo-1.0 'a b'; must foo
mkpkg foo-2.0 a 'lib>=1'
mkpkg lib-1.0 b
updates 'a new dependency takes over a file' foo-2.0 lib-1.0
ok=0
[ "$(cat prefix/b)" = lib-1.0 ] || ok=1
check $ok 'a new dependency takes over a file: its content'

# Packages that do not match their packing list.  The members of a package
# must stay in order, so change the list of members and pack it again.
relist() {	# relist MEMBER... ; packs repo/foo-1.0.tgz again from x/
	(cd x && tar -czf "$W/repo/foo-1.0.tgz" "$@")
}
for case in missing renamed extra; do
	reset
	mkpkg foo-1.0 'a b'
	rm -rf x
	mkdir x
	tar -xzf repo/foo-1.0.tgz -C x
	members=$(tar -tzf repo/foo-1.0.tgz | grep -v '^b$')
	case $case in
	missing) relist $members ;;
	renamed) echo other >x/c; relist $members c ;;
	extra) echo other >x/c; relist $members b c ;;
	esac
	add foo
	ok=0
	ordinary || ok=1
	check $ok "packing list, $case file: ordinary error (exit $rc)"
	ok=0
	! installed foo-1.0 && [ -z "$(find prefix -type f 2>/dev/null)" ] || ok=1
	check $ok "packing list, $case file: not installed"
	rm -f run/*.core
done

# Signed packages.
# A base system without /etc/openssl/openssl.cnf is enough.
printf '[req]\ndistinguished_name=dn\n[dn]\n' >openssl.cnf
OPENSSL_CONF="$W/openssl.cnf"
export OPENSSL_CONF
printf '[ca]\nbasicConstraints=critical,CA:TRUE\n[sign]\nbasicConstraints=CA:FALSE\nextendedKeyUsage=codeSigning,emailProtection\n' >ext.cnf
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj '/CN=test root' \
    -addext basicConstraints=critical,CA:TRUE \
    -keyout ca.key -out ca.pem >>openssl.log 2>&1
openssl req -newkey rsa:2048 -nodes -subj '/CN=test signer' \
    -keyout signer.key -out signer.csr >>openssl.log 2>&1
openssl x509 -req -in signer.csr -CA ca.pem -CAkey ca.key -CAcreateserial \
    -days 2 -extfile ext.cnf -extensions sign -out signer.pem >>openssl.log 2>&1
printf 'VERIFIED_INSTALLATION=always\nCERTIFICATE_ANCHOR_PKGS=%s\n' "$W/ca.pem" >conf

sign() {	# sign NAME ; signs repo/NAME.tgz in place
	mv "repo/$1.tgz" plain.tgz
	timeout 60 "$PKG_ADMIN" x509-sign-package plain.tgz "repo/$1.tgz" \
	    signer.key signer.pem >add.log 2>&1
}

# gzip ignores the zero bytes that make the size a multiple of the block.
for blocks in 1 2; do
	reset
	rm -rf stage
	mkdir stage
	dd if=/dev/urandom of=stage/big bs=1024 count=$((blocks * 64 - 24)) \
	    2>/dev/null
	printf '@name big-1.0\n@cwd %s\nbig\n' "$W/prefix" >plist
	pkg_create -B build-info -c comment -d comment -f plist \
	    -I "$W/prefix" -p "$W/stage" big-1.0.tgz
	pad=$((blocks * 65536 - $(stat -f %z big-1.0.tgz)))
	[ $pad -gt 0 ]
	dd if=/dev/zero bs=1 count=$pad 2>/dev/null >>big-1.0.tgz
	mv big-1.0.tgz repo/
	ok=0
	sign big-1.0 || ok=1
	check $ok "$blocks full blocks: sign"
	if [ $ok = 0 ]; then
		add big
		ok=0
		[ $rc = 0 ] && cmp -s stage/big prefix/big || ok=1
		check $ok "$blocks full blocks: install (exit $rc)"
	fi
done

reset
mkpkg foo-1.0 a; sign foo-1.0; must foo
mkpkg foo-2.0 a 'lib>=1'; sign foo-2.0
mkpkg lib-1.0 b
keeps 'unsigned dependency'
sign lib-1.0
updates 'signed dependency' foo-2.0 lib-1.0

# A hash file without the end of the name line.  The old code read past the
# end of its buffer; only a memory checker sees that.
printf 'pkgsrc signature\n\nversion: 1\npkgname: foo-1.0' >+PKG_HASH
echo 'not a signature' >+PKG_SIGNATURE
member() {	# member FILE : one member of an ar archive
	size=$(($(stat -f %z "$1")))
	printf '%-16s%-12s%-6s%-6s%-8s%-10s`\n' "$1" 0 0 0 100644 $size
	cat "$1"
	[ $((size % 2)) = 0 ] || echo
}
{
	echo '!<arch>'
	member +PKG_HASH
	member +PKG_SIGNATURE
} >short.tgz
rc=0
(cd run && timeout 60 "$PKG_INFO" "$W/short.tgz" >"$W/add.log" 2>&1) || rc=$?
ok=0
ordinary || ok=1
check $ok "short hash file: ordinary error (exit $rc)"

[ $failures = 0 ] || { echo "$failures checks failed"; exit 1; }
echo 'pkg-add-edges: all checks passed'
