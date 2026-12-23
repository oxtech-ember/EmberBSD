#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
#
# An update with pkg_add keeps the old version until the new one is ready:
# a file conflict, a full disk, a broken package or a killed pkg_add leave
# the old version working and the package database whole.
#
# usage: pkg-add-update.sh [PKG_ADD PKG_ADMIN PKG_INFO]
#
# Runs on EmberBSD, as root for the full-disk case (tmpfs).  It uses only its
# own temporary directory, database and prefix.  pkg_add uses the installed
# pkg_create and pkg_delete.

set -eu
PKG_ADD=${1:-/usr/sbin/pkg_add}
PKG_ADMIN=${2:-/usr/sbin/pkg_admin}
PKG_INFO=${3:-/usr/sbin/pkg_info}

W=$(mktemp -d "${TMPDIR:-/tmp}/pkg-update.XXXXXX")
W=$(cd "$W" && pwd -P)
mounted=
cleanup() {
	[ -z "$mounted" ] || umount "$W/prefix" || true
	rm -rf "$W"
}
trap cleanup EXIT
mkdir "$W/run" "$W/repo" "$W/stage"
cd "$W"
failures=0
skipped=0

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
echo 'pkg_add update test' >comment
echo 'VERIFIED_INSTALLATION=never' >conf

file() {	# file PATH TEXT : a file of the next package
	mkdir -p "stage/$(dirname "$1")"
	echo "$2" >"stage/$1"
}

blob() {	# blob PATH KBYTES : a file that does not compress
	mkdir -p "stage/$(dirname "$1")"
	dd if=/dev/urandom of="stage/$1" bs=1024 count="$2" 2>/dev/null
}

program() {	# program VERSION : bin/foo, which prints its version
	mkdir -p stage/bin
	printf '#!/bin/sh\necho %s\n' "$1" >stage/bin/foo
	chmod 755 stage/bin/foo
}

mkpkg() {	# mkpkg NAME LINE... ; the files are in stage/
	name=$1; shift
	{
		echo "@name $name"
		echo "@cwd $W/prefix"
		for line; do echo "$line"; done
	} >plist
	pkg_create -B build-info -c comment -d comment -f plist \
	    ${deinstall:+-k "$deinstall"} \
	    -I "$W/prefix" -p "$W/stage" "$name.tgz"
	mv "$name.tgz" repo/
	rm -rf stage
	mkdir stage
}

add() {		# add ARGUMENT... ; sets rc
	rc=0
	(cd run && PKG_PATH="$W/repo" timeout 120 "$PKG_ADD" \
	    -C "$W/conf" -K "$W/db" "$@" >"$W/add.log" 2>&1) || rc=$?
}

must() {	# must ARGUMENT... : a step that only prepares a case
	add "$@"
	[ $rc = 0 ] || { cat add.log; exit 1; }
}

reset() {
	if [ -n "$mounted" ]; then
		umount "$W/prefix"
		mounted=
	fi
	rm -rf db prefix repo stage
	mkdir repo stage
}

state() {	# all that an installation can change
	{
		find db prefix -mindepth 1 2>/dev/null || true
	} | sort |
	while read -r f; do
		if [ -h "$f" ]; then
			printf '%s -> %s\n' "$f" "$(readlink "$f")"
		elif [ -f "$f" ]; then
			printf '%s %s\n' "$f" "$(cksum <"$f")"
		else
			echo "$f"
		fi
	done
}

leftovers() {	# the temporary files of an update
	find prefix -name '.pkg_add.*' 2>/dev/null
}

works() {	# works : foo 1.0 runs and the database agrees with the disk
	[ "$(prefix/bin/foo 2>/dev/null)" = 1.0 ] &&
	    [ "$("$PKG_INFO" -K "$W/db" -e foo 2>/dev/null)" = foo-1.0 ] &&
	    "$PKG_ADMIN" -K "$W/db" check foo-1.0 >check.log 2>&1
}

refused() {	# refused NAME [ARGUMENT...] : nothing changes
	what=$1; shift
	state >before
	add ${@:--u foo}
	state >after
	ok=0
	[ $rc -gt 0 ] && [ $rc != 124 ] || ok=1
	check $ok "$what: refused (exit $rc)"
	ok=0
	works && cmp -s before after || ok=1
	check $ok "$what: the old version works, nothing changed"
}

kept() {	# kept NAME REASON : the update fails, the old version works
	add -u foo
	ok=0
	[ $rc -gt 0 ] && [ $rc != 124 ] || ok=1
	check $ok "$1: fails (exit $rc)"
	ok=0
	grep -q "$2" add.log || ok=1
	check $ok "$1: the reason is '$2'"
	ok=0
	works && [ ! -d db/foo-2.0 ] && [ ! -d db/lib-1.0 ] || ok=1
	check $ok "$1: the old version works"
	ok=0
	[ -z "$(leftovers)" ] || ok=1
	check $ok "$1: no temporary files stay"
}

base() {	# base FILE... : install foo-1.0 with bin/foo and these files
	program 1.0
	for f; do file "$f" 1.0; done
	mkpkg foo-1.0 bin/foo "$@"
	must foo
}

# File conflicts.
reset
base
file x other; mkpkg other-1.0 x
must other
program 2.0; file x 2.0; mkpkg foo-2.0 bin/foo x
refused 'a file of another package'

reset
base
file x other; mkpkg other-1.0 x
must other
program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
file x lib; mkpkg lib-1.0 x
refused 'a new dependency with a file of another package'

reset
base
file x other; mkpkg other-1.0 x
must other
program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
file l lib; mkpkg lib-1.0 '@pkgcfl other-[0-9]*' l
refused 'a new dependency that conflicts with a package'

reset
base
mkdir -p prefix/v
echo keep >prefix/v/keep
program 2.0; file v 2.0; mkpkg foo-2.0 bin/foo v
refused 'a directory in the way of a file'

reset
base
echo keep >prefix/u
program 2.0; file u/z 2.0; mkpkg foo-2.0 bin/foo u/z
refused 'a file in the way of a directory'

# A link to a disk that is not there: do not put a directory in its place.
reset
base
ln -s /nonexistent/share prefix/share
program 2.0; file share/x 2.0; mkpkg foo-2.0 bin/foo share/x
refused 'a link that leads nowhere in the way of a directory'

# A package that breaks off during the extraction.
truncate_pkg() {	# truncate_pkg NAME : half of repo/NAME.tgz
	size=$(stat -f %z "repo/$1.tgz")
	dd if="repo/$1.tgz" of=half.tgz bs=1024 count=$((size / 2048)) \
	    2>/dev/null
	mv half.tgz "repo/$1.tgz"
}

reset
base
program 2.0; blob big1 300; blob big2 300
mkpkg foo-2.0 bin/foo big1 big2
truncate_pkg foo-2.0
refused 'a package that breaks off'

reset
base
program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
blob l1 300; blob l2 300; mkpkg lib-1.0 l1 l2
truncate_pkg lib-1.0
kept 'a dependency that breaks off' 'Truncated'

# A full disk: the new version does not fit, with or without the old one.
reset
mkdir prefix
if mount -t tmpfs -o -s3m tmpfs "$W/prefix" 2>mount.log; then
	mounted=1
	base
	program 2.0; blob big1 1500; blob big2 2500
	mkpkg foo-2.0 bin/foo big1 big2
	kept 'a full disk' 'Write error\|failed to write'
else
	echo "skip: a full disk: $(cat mount.log)"
	skipped=1
fi

# pkg_add is killed in the middle of the extraction.  The package comes
# through a pipe, which stops after half of it.
reset
base
program 2.0; blob big1 300; blob big2 300
mkpkg foo-2.0 bin/foo big1 big2
size=$(stat -f %z repo/foo-2.0.tgz)
mkfifo pipe
(dd if=repo/foo-2.0.tgz bs=1024 count=$((size / 2048)) 2>/dev/null
    exec sleep 60) >pipe &
feeder=$!
(cd run && exec "$PKG_ADD" -C "$W/conf" -K "$W/db" -u "$W/pipe" \
    >"$W/add.log" 2>&1) &
victim=$!
tries=0
while [ -z "$(leftovers)" ] && [ $tries -lt 10 ]; do
	sleep 1
	tries=$((tries + 1))
done
sleep 2
ok=0
[ -n "$(leftovers)" ] && kill -9 $victim || ok=1
check $ok 'killed while it extracts'
kill -9 $victim 2>/dev/null || true
wait $victim 2>/dev/null || true
kill $feeder 2>/dev/null || true
wait $feeder 2>/dev/null || true
rm -f pipe
ok=0
works || ok=1
check $ok 'killed: the old version works'
add -u foo
ok=0
[ $rc = 0 ] && [ "$(prefix/bin/foo)" = 2.0 ] && [ -z "$(leftovers)" ] &&
    "$PKG_ADMIN" -K "$W/db" check foo-2.0 >check.log 2>&1 || ok=1
check $ok "killed: the same update then succeeds (exit $rc)"

# pkg_add is killed after the old version went: -U installs the new one again.
reset
base
file x 2.0; program 2.0
mkpkg foo-2.0 x "@exec test ! -f $W/die || kill -9 \$PPID" bin/foo
: >die
add -u foo
rm die
ok=0
[ $rc -gt 0 ] && [ ! -e prefix/bin/foo ] && [ -n "$(leftovers)" ] || ok=1
check $ok "killed after the removal: bin/foo is not there yet (exit $rc)"
add -U foo
ok=0
[ $rc = 0 ] && [ "$(prefix/bin/foo)" = 2.0 ] && [ -z "$(leftovers)" ] &&
    "$PKG_ADMIN" -K "$W/db" check foo-2.0 >check.log 2>&1 || ok=1
check $ok "killed after the removal: -U installs foo 2.0 (exit $rc)"

# The old version cannot be removed: it stays, with the packages that need it.
reset
cat >deinstall.sh <<EOF
#!/bin/sh
[ "\$2" != DEINSTALL ] || [ ! -f "$W/refuse" ]
EOF
deinstall=$W/deinstall.sh
base
deinstall=
file b bar; mkpkg bar-1.0 '@pkgdep foo>=1' b
must bar
program 2.0; mkpkg foo-2.0 bin/foo
: >refuse
add -u foo
rm refuse
ok=0
[ $rc -gt 0 ] && works && [ "$(cat db/foo-1.0/+REQUIRED_BY)" = bar-1.0 ] &&
    [ ! -d db/foo-2.0 ] && [ -z "$(leftovers)" ] || ok=1
check $ok "a removal that fails: foo-1.0 stays with +REQUIRED_BY (exit $rc)"

# What an update can change in the layout.
reset
program 1.0
file d/x 1.0; file e 1.0; file plain 1.0
mkpkg foo-1.0 bin/foo d/x e plain
must foo
program 2.0
file d 2.0; file e/y 2.0; file new/deep/f 2.0; file h1 2.0
ln stage/h1 stage/h2
ln -s h1 stage/s
file plain 2.0; chmod 4711 stage/plain
mkpkg foo-2.0 bin/foo d e/y new/deep/f h1 h2 s plain \
    '@exec cat %D/%F >>%D/exec.log' '@pkgdir share/empty'
add -u foo
ok=0
[ $rc = 0 ] && [ "$(cat prefix/d)" = 2.0 ] && [ "$(cat prefix/e/y)" = 2.0 ] &&
    [ "$(cat prefix/new/deep/f)" = 2.0 ] && [ -d prefix/share/empty ] &&
    [ -z "$(leftovers)" ] || ok=1
check $ok "layout: files become directories and back (exit $rc)"
ok=0
[ "$(stat -f %i prefix/h1)" = "$(stat -f %i prefix/h2)" ] &&
    [ "$(readlink prefix/s)" = h1 ] &&
    [ "$(stat -f %Mp%Lp prefix/plain)" = 4711 ] || ok=1
check $ok 'layout: hard link, symbolic link and mode'
ok=0
[ "$(cat prefix/exec.log 2>/dev/null)" = 2.0 ] || ok=1
check $ok 'layout: @exec runs after its file is in place'
ok=0
"$PKG_ADMIN" -K "$W/db" check foo-2.0 >check.log 2>&1 &&
    "$PKG_INFO" -K "$W/db" -Fe "$W/prefix/new/deep/f" 2>/dev/null |
    grep -q '^foo-2.0$' || ok=1
check $ok 'layout: the database knows the files'

reset
base x
program 1.0; file x again; mkpkg foo-1.0 bin/foo x
add -U foo
ok=0
[ $rc = 0 ] && [ "$(cat prefix/x)" = again ] && works &&
    [ -z "$(leftovers)" ] || ok=1
check $ok "the same version again (exit $rc)"

reset
base
program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
file l lib; mkpkg lib-1.0 '@pkgdep foo>=2' l
add -u foo
ok=0
[ $rc = 0 ] && [ -f db/lib-1.0/+CONTENTS ] &&
    [ "$(prefix/bin/foo)" = 2.0 ] || ok=1
check $ok "a new dependency that needs the new version (exit $rc)"

# A warning that does not stop the update appears once.
reset
base
program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
file l lib; mkpkg lib-1.0 l
add -u foo
ok=0
[ $rc = 0 ] && [ "$(grep -c 'lib-1.0: warning: lacks' add.log)" = 1 ] || ok=1
check $ok "one warning for a new dependency (exit $rc)"

# A file that the user changed: the removal keeps it.
reset
program 1.0; file share/x 1.0; mkpkg foo-1.0 bin/foo share/x
must foo
echo mine >prefix/share/x
program 2.0; file share/x/y 2.0; mkpkg foo-2.0 bin/foo share/x/y
add -u foo
ok=0
[ $rc = 0 ] && [ "$(cat prefix/share/x/y)" = 2.0 ] &&
    [ "$(prefix/bin/foo)" = 2.0 ] && [ -z "$(leftovers)" ] || ok=1
check $ok "a changed file becomes a directory (exit $rc)"

reset
program 1.0; file d/x 1.0; mkpkg foo-1.0 bin/foo d/x
must foo
echo mine >prefix/d/x
program 2.0; file d 2.0; mkpkg foo-2.0 bin/foo d
refused_changed() {
	state >before
	add -u foo
	state >after
	ok=0
	[ $rc -gt 0 ] && [ $rc != 124 ] && cmp -s before after || ok=1
	check $ok "a directory with a changed file becomes a file: refused"
}
refused_changed

reset
program 1.0; mkpkg foo-1.0 bin/foo
must foo
echo keep >prefix/u
program 2.0; file u/z 2.0; mkpkg foo-2.0 bin/foo u/z
add -f -u foo
ok=0
[ $rc = 0 ] && [ "$(cat prefix/u/z)" = 2.0 ] || ok=1
check $ok "-f replaces a file that is in the way (exit $rc)"

# A database directory that is relative to the working directory.
reset
base d/x
program 2.0; file d 2.0; file x 2.0; mkpkg foo-2.0 bin/foo d x
rc=0
(cd "$W" && PKG_PATH="$W/repo" timeout 120 "$PKG_ADD" -C "$W/conf" -K db \
    -u foo >"$W/add.log" 2>&1) || rc=$?
ok=0
[ $rc = 0 ] && [ "$(prefix/bin/foo)" = 2.0 ] && [ ! -e prefix/db ] &&
    "$PKG_ADMIN" -K "$W/db" check foo-2.0 >check.log 2>&1 &&
    [ "$("$PKG_INFO" -K "$W/db" -Fe "$W/prefix/x" 2>/dev/null)" = foo-2.0 ] ||
    ok=1
check $ok "a relative -K (exit $rc)"

# A new dependency that needs the old version gone.
reset
base
program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
file l lib; mkpkg lib-1.0 '@pkgcfl foo<2' l
add -u foo
ok=0
[ $rc = 0 ] && [ -f db/lib-1.0/+CONTENTS ] && [ "$(prefix/bin/foo)" = 2.0 ] ||
    ok=1
check $ok "a new dependency that conflicts with the old version (exit $rc)"

for way in 'x x/y' 'x/y x'; do
	old=${way% *}; new=${way#* }
	reset
	base "$old"
	program 2.0; mkpkg foo-2.0 '@pkgdep lib>=1' bin/foo
	file "$new" lib; mkpkg lib-1.0 "$new"
	add -u foo
	ok=0
	[ $rc = 0 ] && [ "$(cat "prefix/$new")" = lib ] &&
	    [ "$(prefix/bin/foo)" = 2.0 ] || ok=1
	check $ok "a new dependency has $new where the old one has $old"
done

# The package that declares a conflict is updated before it can matter.
reset
file a 1; mkpkg a-1.0 '@pkgcfl b-[0-9]*' a
must a
base
program 2.0; mkpkg foo-2.0 '@pkgdep a>=2' '@pkgdep b>=1' bin/foo
file a 2; mkpkg a-2.0 a
file b 1; mkpkg b-1.0 b
add -u foo
ok=0
[ $rc = 0 ] && [ -f db/a-2.0/+CONTENTS ] && [ -f db/b-1.0/+CONTENTS ] || ok=1
check $ok "a conflict of a package that is updated first (exit $rc)"

# A failed removal does not hand the new +PRESERVE to the old version.
reset
cat >deinstall.sh <<EOF
#!/bin/sh
[ "\$2" != DEINSTALL ] || [ ! -f "$W/refuse" ]
EOF
deinstall=$W/deinstall.sh
base
deinstall=
program 2.0
echo 'keep me' >preserve
{ echo "@name foo-2.0"; echo "@cwd $W/prefix"; echo bin/foo; } >plist
pkg_create -B build-info -c comment -d comment -f plist -n preserve \
    -I "$W/prefix" -p "$W/stage" foo-2.0.tgz
mv foo-2.0.tgz repo/
: >refuse
add -u foo
rm refuse
ok=0
[ $rc -gt 0 ] && works && [ ! -f db/foo-1.0/+PRESERVE ] || ok=1
check $ok "a removal that fails: no new +PRESERVE (exit $rc)"

[ $failures = 0 ] || { echo "$failures checks failed"; exit 1; }
if [ $skipped = 0 ]; then
	echo 'pkg-add-update: all checks passed'
else
	echo 'pkg-add-update: checks passed, the full disk case did not run'
fi
