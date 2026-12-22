#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
umask 022
tool=$1
work=$(mktemp -d)
trap 'chmod -R u+w "$work"; rm -rf "$work"' EXIT
cd "$work"
mkdir -p old/etc new/etc root/etc
for tree in old root; do
	printf 'original\n' >"$tree/etc/sys"
	printf 'same\n' >"$tree/etc/keep"
	printf 'secret\n' >"$tree/etc/private"
	printf 'old\n' >"$tree/etc/obsolete"
	printf 'first\n' >"$tree/etc/name"
	ln "$tree/etc/name" "$tree/etc/alias"
	ln -s sys "$tree/etc/ref"
done
echo local >root/etc/keep
chmod 0400 root/etc/private
echo upgrade >new/etc/sys
echo same >new/etc/keep
echo replacement >new/etc/private
chmod 0444 old/etc/private new/etc/private
echo second >new/etc/name
ln new/etc/name new/etc/alias
ln -s keep new/etc/ref
mkdir new/etc/added
echo child >new/etc/added/file
"$tool" "$PWD/root" "$PWD/old" "$PWD/new"
test "$(cat root/etc/sys)" = upgrade
test "$(cat root/etc/keep)" = local
test "$(cat root/etc/private)" = replacement
test "$(stat -f %Lp root/etc/private)" = 400
test ! -e root/etc/obsolete
test "$(readlink root/etc/ref)" = keep
test "$(stat -f %i root/etc/name)" = "$(stat -f %i root/etc/alias)"
test "$(cat root/etc/added/file)" = child
echo third >new/etc/name
rm root/etc/name
echo site-edit >root/etc/name
if "$tool" "$PWD/root" "$PWD/old" "$PWD/new"; then exit 1; fi
test "$(cat root/etc/name)" = site-edit
# A symlink in the cloned system cannot redirect the update to another mount.
rm -rf old new root
mkdir -p old/d new/d root outside
echo old >old/d/key
echo new >new/d/key
echo retained >outside/key
ln -s "$PWD/outside" root/d
if "$tool" "$PWD/root" "$PWD/old" "$PWD/new"; then exit 1; fi
test "$(cat outside/key)" = retained

# A directory that the release only implies has mode 0575, see install.h.
rm -rf old new root
mkdir -p old/gone old/changed old/used old/declared new/added new/mine \
    new/undeclared new/declared root/gone root/changed root/used root/mine \
    root/undeclared root/declared
mkdir old/undeclared
for tree in old root; do
	echo file >"$tree/gone/file"
	echo file >"$tree/changed/file"
	echo file >"$tree/used/file"
done
for leaf in added mine undeclared declared; do
	echo release >"new/$leaf/file"
done
echo site >root/used/site
chmod 0575 old/gone old/changed old/used old/declared new/added new/mine \
    new/undeclared
chmod 0770 root/changed
chmod 0750 root/used root/mine root/undeclared old/undeclared new/declared
"$tool" "$PWD/root" "$PWD/old" "$PWD/new"
# The release drops them: unused ones go, whatever their site mode.
test ! -e root/gone
test ! -e root/changed
test "$(cat root/used/site)" = site
test ! -e root/used/file
test "$(stat -f %Lp root/used)" = 750
# The release ships files in them: existing ones keep the site mode.
test "$(cat root/mine/file)" = release
test "$(stat -f %Lp root/mine)" = 750
test "$(stat -f %Lp root/undeclared)" = 750
test "$(stat -f %Lp root/added)" = 755
# A mode that the release starts to declare applies to an unchanged directory.
test "$(stat -f %Lp root/declared)" = 750
# It still conflicts with a site change, and so does a dropped declared one.
chmod 0700 root/declared
if "$tool" "$PWD/root" "$PWD/old" "$PWD/new"; then exit 1; fi
test "$(stat -f %Lp root/declared)" = 700
chmod -R u+w old new
rm -rf old new root
mkdir -p old/d new root/d
chmod 0700 root/d
if "$tool" "$PWD/root" "$PWD/old" "$PWD/new"; then exit 1; fi
test -d root/d
# tar marks an implied directory.  The mode takes the owner's write
# permission away while tar extracts, so only root can check this.
if [ "$(id -u)" -eq 0 ]; then
	rm -rf old new
	mkdir -p old/implied/recorded new
	echo file >old/implied/recorded/file
	chmod 0750 old/implied/recorded
	tar -cf set.tar -C old ./implied/recorded
	(umask 0202 && tar -xpf set.tar -C new)
	test "$(stat -f %Lp new/implied)" = 575
	test "$(stat -f %Lp new/implied/recorded)" = 750
fi
echo 'PASS: defaults merge, private mode, site changes, hard links and directories'
