#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
"""Run the re(4) attach sizing code with different DMA page sizes."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def fixture(ic):
    regs = (ic / "rtl81x9reg.h").read_text()
    defs = (ic / "rtl81x9var.h").read_text()
    driver = (ic / "rtl8169.c").read_text()
    attach = driver.split("\nre_attach(struct rtk_softc *sc)\n", 1)[1]
    start = attach.index("\n", attach.index("ether_sprintf(eaddr));"))
    end = attach.index("aprint_verbose_dev", start)
    desc = re.search(r"struct re_desc \{[^}]*\};", regs).group()
    names = ("RE_TX_DESC_CNT", "RE_RX_DESC_CNT", "RE_TX_LIST_SZ",
             "RE_RX_LIST_SZ", "RE_RX_DMAMEM_SZ", "RE_IP4CSUMTX_",
             "RE_NEXT_TX_DESC", "RE_NEXT_RX_DESC", "RE_TXPADOFF")
    macros = "\n".join(line for line in defs.splitlines()
                       if line.startswith("#define ") and
                       line.split()[1].startswith(names))
    return """
#include <stdint.h>
#include <stdio.h>
#define ETHER_HDR_LEN 14
#define PAGE_SIZE page
""" + desc + "\n" + macros + """
struct rtk_softc {
        struct { int re_tx_desc_cnt, re_rx_desc_cnt; } re_ldata;
};

static int
check(unsigned page, int tx, int rx, int wanttx, int wantrx)
{
        struct rtk_softc storage = { { tx, rx } }, *sc = &storage;
""" + attach[start:end] + """
        printf("page %u, TX %zu bytes, RX with pad %zu bytes\\n",
            page, RE_TX_LIST_SZ(sc), RE_RX_DMAMEM_SZ);
        return RE_TX_DESC_CNT(sc) != wanttx || RE_RX_DESC_CNT(sc) != wantrx ||
            RE_TX_LIST_SZ(sc) > page || RE_RX_DMAMEM_SZ > page ||
            RE_TXPADOFF + RE_IP4CSUMTX_PADLEN > RE_RX_DMAMEM_SZ ||
            RE_NEXT_TX_DESC(sc, wanttx - 1) != 0 ||
            RE_NEXT_RX_DESC(sc, wantrx - 1) != 0;
}

int
main(void)
{
        int failed = check(4096, RE_TX_DESC_CNT_8169, RE_RX_DESC_CNT_8169,
            256, 128);
        failed |= check(4096, RE_TX_DESC_CNT_8139, RE_RX_DESC_CNT_8139,
            64, 64);
        failed |= check(8192, RE_TX_DESC_CNT_8169, RE_RX_DESC_CNT_8169,
            512, 256);
        failed |= check(16384, RE_TX_DESC_CNT_8169, RE_RX_DESC_CNT_8169,
            1024, 256);
        return failed;
}
"""


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", required=True, help="Host C compiler")
    args = parser.parse_args()
    ic = Path(__file__).resolve().parents[2] / "sys/dev/ic"
    with tempfile.TemporaryDirectory(prefix="re-ring-") as tmp:
        exe = Path(tmp) / "ring"
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-x", "c", "-", "-o", exe],
                       input=fixture(ic), text=True, check=True)
        raise SystemExit(subprocess.run([exe]).returncode)
