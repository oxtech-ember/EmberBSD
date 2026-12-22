#!/bin/sh
# Origin: EmberBSD - check the card commands of one SDIO receive pass.
set -eu
src=${1:-$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/rtw88-irq.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir "$tmp/dev"
ln -s "$src/sys/dev/ic" "$tmp/dev/ic"
ln -s "$src/sys/dev/sdmmc" "$tmp/dev/sdmmc"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$tmp" \
    "$src/sys/dev/sdmmc/rtw88_sdio_irq.c" \
    "$src/ember/tools/rtw88-sdio-irq-contract.c" -o "$tmp/test"
"$tmp/test"
