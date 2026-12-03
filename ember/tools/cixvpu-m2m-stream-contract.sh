#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Only the UVM object allocator/refcount is simulated. Target builds use the
# native system ABI. A separate kernel/VM fixture exercises the actual pager.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)}
work=$(mktemp -d "${TMPDIR:-/tmp}/cixvpu-stream.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/sys" "$work/uvm" "$work/dev"
ln -s "$src/sys/dev/ic" "$work/dev/ic"
ln -s "$src/sys/sys/videoio.h" "$work/sys/videoio.h"
ln -s "$src/sys/sys/ioccom.h" "$work/sys/ioccom.h"
for h in sys/atomic.h sys/systm.h uvm/uvm_extern.h uvm/uvm_aobj.h uvm/uvm_object.h; do
    cp "$src/ember/tools/cixvpu-m2m-stream-uvm.h" "$work/$h"
done
"${CC:-cc}" -std=c11 -D_DEFAULT_SOURCE -O2 -Wall -Wextra -Werror ${CFLAGS:-} \
    -include "$src/ember/tools/cixvpu-m2m-test-abi.h" \
    -I"$work" "$src/ember/tools/cixvpu-m2m-stream-contract.c" \
    "$src/sys/dev/ic/cixvpu_m2m_mem.c" "$src/sys/dev/ic/cixvpu_m2m_stream.c" \
    "$src/sys/dev/ic/cixvpu_queue.c" -o "$work/contract"
if [ "${CIXVPU_COMPILE_ONLY:-0}" = 1 ]; then
    cp "$work/contract" "${CIXVPU_M2M_STREAM_OUTPUT:?missing target ELF output path}"
else
    "$work/contract"
fi
