#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Run as root only in a disposable single-root guest with the test marker.
set -eu
set -o pipefail
export PATH=/sbin:/usr/sbin:/bin:/usr/bin LC_ALL=C OPENSSL_CONF=/dev/null
umask 077
test "$#" -eq 0
test "$(id -u)" -eq 0
test "$(uname -p)" = aarch64
marker=/fixture/allow-package-pins
test -f "$marker"
test ! -L "$marker"
test "$(stat -f '%u:%Lp:%l' "$marker")" = 0:600:1
test "$(cat "$marker")" = disposable-pin-test-v1
grep -Eq '"profile"[[:space:]]*:[[:space:]]*"pin-test"' /etc/ember-update-profile.json
work=$(mktemp -d /var/tmp/package-pins.XXXXXXXX)
anchor=/etc/openssl/emberbsd-release-root.pem
cp -p "$anchor" "$work/anchor"
cleanup() {
	cp -p "$work/anchor" "$anchor"
	cmp "$work/anchor" "$anchor"
	cd /
	rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cd "$work"
check_stage() {
	for stage in /var/tmp/ember-pkgs.*; do
		if test -e "$stage"; then echo "package stage remains: $stage" >&2; exit 1; fi
	done
}
check_stage
mkdir packages payload
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj '/CN=Package test CA' \
    -addext 'basicConstraints=critical,CA:TRUE' -addext 'keyUsage=critical,keyCertSign,cRLSign' \
    -keyout ca.key -out ca.pem 2>ca.log
openssl req -newkey rsa:2048 -nodes -subj '/CN=Package test signer' \
    -keyout signer.key -out signer.csr 2>signer.log
printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'keyUsage=critical,digitalSignature' \
    'extendedKeyUsage=codeSigning,emailProtection' >leaf.ext
openssl x509 -req -in signer.csr -CA ca.pem -CAkey ca.key -set_serial 7 -days 2 \
    -extfile leaf.ext -out signer.pem
cp ca.pem "$anchor"
printf '%s\n' "OPSYS=$(uname -s)" "OS_VERSION=$(uname -r)" \
    "MACHINE_ARCH=$(uname -p)" "PKGTOOLS_VERSION=$(pkg_create -V)" >common

make_package() {
	name=$1
	shift
	printf '%s\n' "$name" >"payload/${name%-*}"
	cp common BUILD_INFO
	case "$name" in
	pin-lib-1.0|pin-lib-2.0) echo 'PROVIDES=/usr/pkg/pin-lib' >>BUILD_INFO ;;
	esac
	: >PLIST
	for pattern do echo "@pkgdep $pattern" >>PLIST; done
	printf '%s\n' "${name%-*}" >>PLIST
	pkg_create -B BUILD_INFO -c '-Package pin test' -d '-Package pin test' \
	    -f PLIST -p "$work/payload" -I /usr/pkg "$name.tgz"
	pkg_admin x509-sign-package "$name.tgz" "packages/$name.tgz" signer.key signer.pem
}

apply() {
	rows=
	for name do
		file=packages/$name.tgz
		manual=',"manual":true'
		case "$name" in pin-lib-*) manual= ;; esac
		rows=$rows${rows:+,}'{"name":"'$name'","size":'$(stat -f %z "$file")',"sha256":"'$(sha256 -q "$file")'"'$manual'}'
	done
	cat >plan.json <<JSON
{
  "schema":"emberbsd.install-plan.v1","profile":"pin-test",
  "target":{"arch":"aarch64","triplet":"aarch64--netbsd","abi":"netbsd-11","runtime":"libc++"},
  "os_generation":0,"os_commit":null,"os_update_sha256":null,"packages":[$rows]
}
JSON
	/usr/libexec/ember-install-slot packages "$work"
}

refuse() {
	expected=$1
	shift
	if apply "$@" >failure 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi
	grep -Fq "$expected" failure || { cat failure; exit 1; }
	check_stage
	cmp ca.pem "$anchor"
	for base in pin-lib pin-a pin-b; do pkg_info -K /usr/pkg/pkgdb -e "$base-1.0"; done
	echo "Refused $* ($expected)"
}

make_package pin-lib-doc-1.0
for version in 1.0 2.0 3.0; do
	make_package pin-lib-$version
	make_package pin-a-$version pin-lib-$version 'pin-lib-doc>=1.0'
	make_package pin-b-$version pin-lib-$version
done
make_package pin-new-1.0 pin-lib-1.0
apply pin-lib-doc-1.0 pin-lib-1.0 pin-a-1.0 pin-b-1.0
refuse 'has no replacement' pin-lib-2.0 pin-a-2.0
refuse 'incompatible dependency' pin-lib-2.0 pin-a-2.0 pin-b-3.0
refuse 'incompatible dependency' pin-a-2.0 pin-lib-2.0 pin-b-2.0
refuse 'incompatible dependency' pin-new-1.0 pin-lib-2.0 pin-a-2.0 pin-b-2.0
test ! -e /usr/pkg/pkgdb/pin-new-1.0
refuse 'no longer provides' pin-lib-3.0 pin-a-3.0 pin-b-3.0
mv packages/pin-b-2.0.tgz signed.tgz
cp pin-b-2.0.tgz packages/
refuse 'chroot failed' pin-lib-2.0 pin-a-2.0 pin-b-2.0
mv signed.tgz packages/pin-b-2.0.tgz
apply pin-lib-2.0 pin-a-2.0 pin-b-2.0
check_stage
for base in pin-lib pin-a pin-b; do pkg_info -K /usr/pkg/pkgdb -e "$base-2.0"; done
grep -iq '^automatic=yes$' /usr/pkg/pkgdb/pin-lib-2.0/+INSTALLED_INFO
for base in pin-a pin-b; do
	info="/usr/pkg/pkgdb/$base-2.0/+INSTALLED_INFO"
	if test -f "$info" && grep -iq '^automatic=yes$' "$info"; then exit 1; fi
	pkg_info -K /usr/pkg/pkgdb -qn "$base-2.0" | grep -Fx pin-lib-2.0
done
pkg_admin -K /usr/pkg/pkgdb check pin-lib-2.0 pin-a-2.0 pin-b-2.0
cleanup
trap - EXIT
echo PACKAGE_PINS_COMPLETE
