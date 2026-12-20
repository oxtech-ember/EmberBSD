#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
# Compare guard discovery with the selected make's object directory resolution.
set -eu
test "$#" -eq 1 || { echo "Usage: $0 SDK_BMAKE" >&2; exit 2; }
make=$1
src=$(cd "$(dirname "$0")/../.." && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
work=$(cd "$work" && pwd -P)
cd "$src"
unset MAKEOBJDIRPREFIX
MAKEOBJDIR='${.CURDIR:S,^'"$src"','"$work"'/obj,}'
export MAKEOBJDIR
query()
{
    "$make" -m "$src/share/mk" -f "$work/probe.mk" MAKECONF=/dev/null \
        NETBSDSRCDIR="$src" NETBSDOBJDIR="$work/obj" _SRC_TOP_= \
        MACHINE=evbarm MACHINE_ARCH=aarch64 USETOOLS=yes TOOLDIR="$work/tools" \
        TOOLCHAIN_MISSING=yes "$@" obj
}
cat > "$work/probe.mk" <<'EOF_MK'
.include "${NETBSDSRCDIR}/external/ibm-public/postfix/Makefile.inc"
HOSTLIB= test
.include "${NETBSDSRCDIR}/external/apache2/llvm/Makefile.inc"
EOF_MK
set -- -V '${POBJDIR.dns}' -V '${LLVM_TOOLCONF_OBJDIR}' -V '${LLVM_INCLUDE_OBJDIR}'
expected=$(query "$@")
test "$expected" = "$src/external/ibm-public/postfix/lib/dns
$src/tools/llvm
$src/tools/llvm-include"
test "$(query EMBER_EMPTY_OBJDIR=yes "$@")" = "$expected"
mkdir -p "$work/obj/external/ibm-public/postfix/lib/dns" "$work/obj/tools/llvm"
test "$(query "$@")" = "$work/obj/external/ibm-public/postfix/lib/dns
$work/obj/tools/llvm
$src/tools/llvm-include"
echo "PASS: empty and populated object directories select the expected paths"

# A version file can omit either optional component.
cat > "$work/probe.mk" <<'EOF_MK'
LIB= sample
.include <bsd.lib.mk>
EOF_MK
versions()
{
    query SHLIB_VERSION_FILE="$work/shlib_version" -V '${SHLIB_MAJOR}.${SHLIB_MINOR}.${SHLIB_TEENY}'
}
printf '%s\n' major=5 minor=0 > "$work/shlib_version"
test "$(versions)" = '5.0.'
printf '%s\n' major=7 teeny=3 > "$work/shlib_version"
test "$(versions)" = '7..3'
echo "PASS: absent version fields do not shift other components"
