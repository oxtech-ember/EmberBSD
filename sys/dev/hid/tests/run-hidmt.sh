#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
tests=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
hid=$(dirname -- "$tests")
sys=$(CDPATH= cd -- "$hid/../.." && pwd)
# HIDMT_SRC_SYS: use hid.c, hidmt.c and hidmtvar.h of another sys/ tree (the
# red run of the review regressions against the pre-review sources).
if [ -n "${HIDMT_SRC_SYS:-}" ]; then
    hid=$HIDMT_SRC_SYS/dev/hid
    sys=$HIDMT_SRC_SYS
fi
cc=${CC:-cc}
# glibc hides the BSD types (u_char, struct timespec) under strict C23.
CFLAGS="-D_DEFAULT_SOURCE ${CFLAGS:-}"
build=${BUILD_DIR:-$(mktemp -d)}
mkdir -p "$build"
if [ -z "${BUILD_DIR:-}" ]; then
    trap 'rm -f "$build/hid.o" "$build/baseline.o" "$build/t_hidmt" "$build/t_hidmt_hybrid" "$build/t_hidmt_gesture" "$build/t_hidmt_lifecycle" "$build/t_hidmt_pinch" "$build/t_hidmt_drag" "$build/t_hidmt_drag3" "$build/t_hidmt_bdrag" "$build/t_hidmt_scale"; rmdir "$build"' EXIT HUP INT TERM
fi
# The existing HID parser retains its native warning policy.
"$cc" -std=c23 ${CFLAGS:-} -I"$tests/include" -idirafter "$sys" \
    -c "$hid/hid.c" -o "$build/hid.o"
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt.c" -o "$build/t_hidmt"
"$build/t_hidmt"
# Frozen pre-hybrid hidmt.c with renamed symbols: golden reference.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -Dhidmt_parse=old_hidmt_parse -Dhidmt_decode=old_hidmt_decode \
    -Dhidmt_pointer_update=old_hidmt_pointer_update \
    -I"$tests/include" -idirafter "$sys" -c "$tests/hidmt_baseline.c" \
    -o "$build/baseline.o"
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$build/baseline.o" \
    "$hid/hidmt.c" "$tests/t_hidmt_hybrid.c" -o "$build/t_hidmt_hybrid"
"$build/t_hidmt_hybrid"
# Three/four-finger gestures on the real ELAN descriptor.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_gesture.c" -o "$build/t_hidmt_gesture"
"$build/t_hidmt_gesture"
# Review Dev Bots #472: lifecycle reset, lost frames, timer rule.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} ${LIFECYCLE_CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_lifecycle.c" -o "$build/t_hidmt_lifecycle"
"$build/t_hidmt_lifecycle"

# Native two-finger pinch, arbitration and lifecycle contracts.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_pinch.c" -o "$build/t_hidmt_pinch"
"$build/t_hidmt_pinch"

# Tap and drag (HIDMT_TAP_DRAG): hold, expiry, double tap.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_drag.c" -o "$build/t_hidmt_drag"
"$build/t_hidmt_drag"

# Three-finger drag (HIDMT_DRAG3): arm, start, lift order, gestures, scroll.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_drag3.c" -o "$build/t_hidmt_drag3"
"$build/t_hidmt_drag3"

# Drag with the mechanical button: one finger holds, a second one moves.
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_bdrag.c" -o "$build/t_hidmt_bdrag"
"$build/t_hidmt_bdrag"

# Contact units of a low-resolution pad (Synaptics SYNA32E2).
"$cc" -std=c23 -Wall -Wextra -Werror ${CFLAGS:-} \
    -I"$tests/include" -idirafter "$sys" "$build/hid.o" "$hid/hidmt.c" \
    "$tests/t_hidmt_scale.c" -o "$build/t_hidmt_scale"
"$build/t_hidmt_scale"
