#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Run the builder tests that need no hardware and no prepared SDK.
# BMAKE names a BSD make and NAWK a one-true-awk.
set -u
[ "$#" -eq 0 ] || { echo "usage: $0" >&2; exit 2; }
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$src" || exit 1
make=${BMAKE:-$(command -v bmake)}
awk=${NAWK:-$(command -v nawk || command -v original-awk)}
python=${PYTHON:-$(command -v python3)}
sh=$(command -v sh)
ruby=${RUBY:-$(command -v ruby)}
for tool in "$make" "$awk" "$python" "$sh" "$ruby"; do
	[ -n "$tool" ] && [ -x "$tool" ] || {
		echo 'set BMAKE, NAWK, PYTHON and RUBY to executables' >&2; exit 2;
	}
done
log=$(mktemp "${TMPDIR:-/tmp}/builder-tests.XXXXXXXX") || exit 1
trap 'rm -f "$log"' EXIT HUP INT TERM
failed=0
count=0

# Run one test.  Show its output only when it fails.
run() {
	name=$1
	shift
	count=$((count + 1))
	start=$(date +%s)
	if "$@" > "$log" 2>&1 < /dev/null; then
		result=PASS
	else
		result=FAIL
		failed=$((failed + 1))
	fi
	echo "$result $(($(date +%s) - start))s $name"
	[ "$result" = PASS ] || tail -n 40 "$log"
}
py() { run "$1" "$python" "$@"; }

py ember/boot/test-uboot-ffs-slots.py
py ember/image/test-efiboot-slots.py
run ember/image/test-preseed.sh "$sh" ember/image/test-preseed.sh
py ember/image/test-provision-ffs-image.py
py ember/image/test-recovery-image.py
py ember/image/test-target-acceptance-modes.py
py ember/image/test-target-acceptance-mount.py --sh "$sh" --awk "$awk"
run ember/image/test-target-acceptance-root.sh \
    env HOST_SH="$sh" HOST_AWK="$awk" PYTHON="$python" \
    "$sh" ember/image/test-target-acceptance-root.sh
py ember/image/test-target-acceptance-runner.py --sh "$sh"
py ember/image/test-workstation-profiles.py
run ember/tests/build-kernel.sh "$sh" ember/tests/build-kernel.sh
run ember/tests/drm2-build-bug.sh "$sh" ember/tests/drm2-build-bug.sh
run ember/tests/install-kernel.sh "$sh" ember/tests/install-kernel.sh
run ember/tests/makefs-rdev.sh "$sh" ember/tests/makefs-rdev.sh
run ember/tests/objdir-queries.sh "$sh" ember/tests/objdir-queries.sh "$make"
py ember/tests/release-params-repro.py --make "$make"
py ember/tests/runtime-helper-sets.py --make "$make" --awk "$awk"
py ember/tests/source-version.py "$make"
run ember/tests/installer-release-profile.rb \
    "$ruby" ember/tests/installer-release-profile.rb "$make"
py ember/tools/tests/imported-gcc16/test-nvi-source.py

echo "$((count - failed)) of $count builder tests passed"
[ "$failed" -eq 0 ]
