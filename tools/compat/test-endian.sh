#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
# Run with a host compiler. Neither configure probe may find a compat shim.
set -eu
cd "$(dirname "$0")"
cc=${1:?usage: test-endian.sh HOST_CC}

probe()
{
	"$cc" -M "$@" -x c - <<'EOF'
#if __has_include(<endian.h>)
#include <endian.h>
#define HAVE_ENDIAN_H 1
#endif
#if __has_include(<sys/endian.h>)
#include <sys/endian.h>
#endif
EOF
}

native=$(probe)
compat=$(probe -I. -I./sys)
if [ "$native" != "$compat" ]; then
	echo "compat changes host endian header resolution" >&2
	exit 1
fi
