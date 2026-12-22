#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Pass the program built from modules-conf.c, ../modconf.c and ../merge.c.
set -eu
umask 022
tool=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p root/etc empty/etc outside link
printf '%s\n' '# efidrm is the panel driver' '  efidrm  verbose=true' \
    'efidrmx' 'if_iwx' 'efidrm#comment' 'efidrm' >root/etc/modules.conf
printf '%s\n' '# efidrm is the panel driver' '  efidrm618  verbose=true' \
    'efidrmx' 'if_iwx' 'efidrm618#comment' 'efidrm618' >expected
chmod 600 root/etc/modules.conf
"$tool" "$PWD/root" efidrm efidrm618
cmp expected root/etc/modules.conf
test "$(stat -f %Lp root/etc/modules.conf)" = 600
test "$(ls -A root/etc)" = modules.conf
# No file is not an error, and no file appears.
"$tool" "$PWD/empty" efidrm efidrm618
test ! -e empty/etc/modules.conf
# A symlink cannot redirect the change to another system.
printf 'efidrm\n' >outside/modules.conf
ln -s "$PWD/outside" link/etc
if "$tool" "$PWD/link" efidrm efidrm618; then exit 1; fi
rm link/etc
mkdir link/etc
ln -s "$PWD/outside/modules.conf" link/etc/modules.conf
if "$tool" "$PWD/link" efidrm efidrm618; then exit 1; fi
test "$(cat outside/modules.conf)" = efidrm
echo 'PASS: module rename keeps arguments, comments, mode and foreign files'
