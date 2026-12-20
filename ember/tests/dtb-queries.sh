#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
# Check empty, multiple and single overlay lists with the selected bmake.
set -eu
test "$#" -eq 1 || { echo "Usage: $0 SDK_BMAKE" >&2; exit 2; }
make=$1
src=$(cd "$(dirname "$0")/../.." && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir boards
cat > boards/Makefile <<'EOF_MK'
first-dtbs= base.dtb panel.dtbo
last-dtbs= last.dtbo
.if !defined(CONFIG_TEST)
.error Missing architecture flags
.endif
EOF_MK
cat > Makefile <<'EOF_MK'
DTS= first.dtb plain.dtb last.dtb
DTSMAKEVARS= CONFIG_TEST=y
ARCHDTSDIR= ${.CURDIR}
DTSSUBDIR= boards
.include <bsd.dtb.mk>
EOF_MK
values=$("$make" -m "$src/share/mk" MAKECONF=/dev/null MACHINE=evbarm \
    MACHINE_ARCH=aarch64 NETBSDSRCDIR="$src" USETOOLS=no TOOLCHAIN_MISSING=yes \
    -V '${DTOVERLAYS_first.dtb}' -V '${DTOVERLAYS_plain.dtb}' \
    -V '${DTOVERLAYS_last.dtb}' -V '${DTSBASE}' obj)
test "$values" = 'base.dtb panel.dtbo

last.dtbo
plain.dtb'
echo "PASS: DTB overlay lists preserve their keys and order"
