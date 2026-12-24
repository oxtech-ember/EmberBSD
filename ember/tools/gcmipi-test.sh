#!/bin/sh
# Origin: EmberBSD - test the sensor code against a model of its registers.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gcmipi.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
# The kernel headers give way to the definitions of the test.
sed -e '/^#include <sys\//d' -e '/^#include <dev\//d' \
    -e '/^#ifndef _DEV_I2C_GCMIPI_H_/d' -e '/^#define _DEV_I2C_GCMIPI_H_/d' \
    -e '/^#endif.*_DEV_I2C_GCMIPI_H_/d' "$src/sys/dev/i2c/gcmipi.h" \
    > "$tmp/gcmipi.inc"
sed -e '/^#include <sys\//d' -e '/^#include <dev\//d' -e '/^__KERNEL_RCSID/d' \
    "$src/sys/dev/i2c/gcmipi.c" >> "$tmp/gcmipi.inc"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$tmp" -I"$src/sys" \
    "$src/ember/tools/gcmipi-test.c" -o "$tmp/test"
"$tmp/test"
