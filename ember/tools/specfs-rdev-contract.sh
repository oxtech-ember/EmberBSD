#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Run spec_node_init() of specfs with node numbers from a file system.
set -eu
[ "$#" -eq 0 ] || exit 2
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/specfs-rdev.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
spec="$src/sys/miscfs/specfs/spec_vnops.c"

# The number macros of the kernel, not those of the build host.
awk '
/^#define[ \t]+(major|minor|makedev)\(/ { define = 1; found++ }
define { print; if (!/\\$/) define = 0 }
END { if (found != 3) exit 1 }
' "$src/sys/sys/types.h" > "$work/dev.inc"
awk '/^#define[ \t]+SPECHSZ/ { print; found = 1 }
/^#if.*SPECHSZ/ { hash = 1 }
hash { print }
hash && /^#endif/ { exit }
END { if (!found || !hash) exit 1 }' "$spec" > "$work/hash.inc"
awk '/^spec_node_init\(/ { body = 1; print "static void" }
body { print }
body && /^}/ { done = 1; exit }
END { if (!done) exit 1 }' "$spec" > "$work/init.inc"

# CFLAGS is an intentional compiler argument list.
${CC:-cc} -std=c11 -Wall -Wextra -Werror ${CFLAGS:-} -I"$work" \
    "$src/ember/tools/specfs-rdev-contract.c" -o "$work/test"
if [ -n "${TEST_RUNNER:-}" ]; then
	"$TEST_RUNNER" "$work/test"
else
	"$work/test"
fi
