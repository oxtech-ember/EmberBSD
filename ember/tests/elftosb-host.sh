#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
# Use the ARMv7 make wrapper from the C-only LLVM bootstrap stage.
set -eu
[ "$#" -eq 1 ] || { echo 'usage: elftosb-host.sh NBMAKE_EVBARM' >&2; exit 2; }
make=$1
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
cd "$src/tools/elftosb"
[ "$("$make" -v MACHINE_CPU)" = arm ]
[ "$("$make" -v EMBER_LLVM_RUNTIME_PHASE)" = bootstrap ]
sources=$("$make" -v SRCS)
case " $sources " in
    *' Blob.cpp '*) ;;
    *) echo 'Host elftosb lacks the common library sources' >&2; exit 1 ;;
esac
"$make" -n dependall >/dev/null
