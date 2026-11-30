#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# The amd64 interrupt stubs must call C code with an ABI-aligned stack.
# The source check runs on all hosts.  An amd64 ELF host also runs the stubs
# in user space.
set -eu
source_bad=0
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
: "${CC:=cc}"
vector=${AMD64_VECTOR:-$src/sys/arch/amd64/amd64/vector.S}
frameasm=$src/sys/arch/amd64/include/frameasm.h

# These calls run on the trapframe, without the old level below it.  All
# other C calls of vector.S must use INTR_CALL.
awk '
    /^[ \t]*callq?[ \t]/ && !/^\tcall\tfunc[ \t]/ &&
    !/_C_LABEL\((ddb_ipi|pmap_tlb_intr|panic)\)/ && !/xen_failsafe_handler/ {
	print FILENAME ":" FNR ": C call without INTR_CALL: " $0; bad = 1
    }
    /INTR_CALL\(/ && !/define/ { n++ }
    END {
	if (n != 7) { print FILENAME ": " n + 0 " INTR_CALL uses, not 7"; bad = 1 }
	exit bad
    }' "$vector" || source_bad=1

case $(uname -s):$(uname -m) in
[!D]*:amd64|[!D]*:x86_64) ;;
*)	echo "source check only: the stubs need an amd64 ELF host"; exit $source_bad ;;
esac
work=$(mktemp -d "${TMPDIR:-/tmp}/amd64-intr-stack.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

# One "#define NAME" with its continuation lines, if the file has it.
define() {
	awk -v n="$2" '$0 ~ "^#[ \t]*define[ \t]+" n "([ \t(]|$)" { on = 1 }
	    on { print; if ($0 !~ /\\$/) exit }' "$1"
}
range() {
	awk -v b="IDTVEC($2)" -v e="IDTVEC_END($3)" '$0 == b { on = 1 }
	    on { print } $0 == e { exit }' "$1"
}
for m in INTR_SAVE_GPRS INTR_RECURSE_HWFRAME INTR_RECURSE_ENTRY; do
	define "$frameasm" $m
done > "$work/frameasm.inc"
{ define "$vector" INTR_CALL; define "$vector" INTRSTUB; } \
    > "$work/vector-macros.inc"
for v in lapic_ipi lapic_ltimer hyperv_hypercall; do
	range "$vector" recurse_$v resume_$v
done > "$work/vector-lapic.inc"
range "$src/sys/arch/amd64/amd64/spl.S" spllower spllower \
    > "$work/spllower.inc"
for f in frameasm vector-macros vector-lapic spllower; do
	[ -s "$work/$f.inc" ] || { echo "cannot extract $f" >&2; exit 1; }
done

# Only this header: its directory also has a kernel <signal.h>.
cp "$src/sys/arch/amd64/include/frame_regs.h" "$work/"

# Absolute per-CPU variables: no PIE.  Some drivers do not know -no-pie.
compile() {
	$CC -m64 -std=gnu11 -O2 -Wall -Wextra -Werror -fno-pie -no-pie \
	    -Wno-unused-command-line-argument \
	    -I"$work" -I"$src/ember/tools" "$@"
}
compile "$src/ember/tools/amd64-intr-stack-offsets.c" -o "$work/offsets"
"$work/offsets" > "$work/offsets.h"
compile "$src/ember/tools/amd64-intr-stack-contract.c" \
    "$src/ember/tools/amd64-intr-stack-contract.S" -o "$work/check"
"$work/check"
exit $source_bad
