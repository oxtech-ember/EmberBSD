#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
set -eu
src=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/cixvpu-runtime-irq.XXXXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
for file in sys/dev/acpi/cixvpu_acpi_runtime_irq.h sys/dev/acpi/cixvpu_acpi_runtime_irq.c; do
    sed '/^#include /d' "$src/$file" >> "$work/irq-source.inc"
done
: "${CC:=cc}"
"$CC" -std=c11 -Wall -Wextra -Werror ${CFLAGS:-} -I"$work" -I"$src/sys/dev/ic" \
    "$src/ember/tools/cixvpu-runtime-irq-contract.c" "$src/sys/dev/ic/cixvpu_resources.c" \
    -o "${CIXVPU_IRQ_TEST_OUTPUT:-$work/test}"
${TEST_RUNNER:-} "${CIXVPU_IRQ_TEST_OUTPUT:-$work/test}"
