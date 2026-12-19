#!/bin/sh
set -eu

cd "$(dirname "$0")"
root=$(cd ../../.. && pwd)
compiler=${CC:-cc}
python=${PYTHON:-python3}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/pmc-ssram.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

compile()
{
    "$python" - "$1" "$tmp/ichsmb-ssram-functions.inc" <<'PY'
from pathlib import Path
import re
import sys

source = Path(sys.argv[1]).read_text()
functions = (
    "ichsmb_ssram_read_addr",
    "ichsmb_pmc_addr_ok",
    "ichsmb_ssram_pwrm",
)
with Path(sys.argv[2]).open("w") as out:
    for name in functions:
        pattern = rf"^static [^\n]+\n{name}\([^{{]+\n\{{\n[\s\S]*?^\}}$"
        match = re.search(pattern, source, re.M)
        if not match:
            sys.exit(f"{name} not found in {sys.argv[1]}")
        out.write(match.group() + "\n\n")
PY
    "$compiler" -std=c11 -Wall -Wextra -Werror \
        -Wno-unused-function -DMODEL_BUS_BITS="$2" -I "$root/sys" -I "$tmp" \
        pmc-ssram-model.c -o "$tmp/model"
}

    compile "$root/sys/dev/pci/ichsmb.c" 64
    for test in disabled-msi already-enabled other-command-bits 32bit-bar \
        soc-map-fails enable-fails missing-pch pch-map-fails invalid-pch-id \
        invalid-pwrm-span restore-fails missing-soc invalid-csr unassigned-bar \
        malformed-bar unaligned-bar io-bar
    do
        "$tmp/model" "$test"
    done
    compile "$root/sys/dev/pci/ichsmb.c" 32
    "$tmp/model" bar-above-32bits
    "$tmp/model" 32bit-bar
    "$tmp/model" invalid-pwrm-span
