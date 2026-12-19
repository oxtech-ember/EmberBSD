#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
# Run the production dequeue function with an interrupt at lock entry.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
pci=$here/../../sys/dev/pci
work=$(mktemp -d "${TMPDIR:-/tmp}/virtio-dequeue.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
awk '
    /^virtio_dequeue\(/ {print prev; copy=1}
    copy {print}
    copy && /^}/ {exit}
    {prev=$0}
' "$pci/virtio.c" > "$work/virtio_dequeue.inc"
test -s "$work/virtio_dequeue.inc"
${CC:-cc} ${CFLAGS:--O2 -g} -std=gnu11 -Wall -Wextra -Werror -UNDEBUG \
    -I "$work" -I "$pci" "$here/virtio-dequeue.c" -o "$work/check"
"$work/check"
