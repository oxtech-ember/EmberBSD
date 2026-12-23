#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
"""Check CPU pinning when rtw88 schedules its network software interrupt."""

import argparse
from pathlib import Path
import subprocess
import tempfile

source = Path(__file__).resolve().parents[2] / "sys/dev/ic/rtw88_net.c"
driver = source.read_text()
worker = driver.split("\nrtw88_net_state_work(", 1)[1].split("\n}", 1)[0]
wake = next(line.strip() for line in worker.splitlines() if "softint" in line)
prefix = "static inline void\nrtw88_net_schedule_softint("
start = driver.index(prefix)
end = driver.index("\n}", start) + 2
helper = driver[start:end]
rfk = source.with_name("rtw88_net_rfk.inc").read_text()
if "softint_schedule(" in driver[:start] + driver[end:] + rfk:
    raise SystemExit("An rtw88 caller can bypass the CPU pin")

fixture = r'''
#include <assert.h>
struct rtw88_net { void *softint; };
static int depth, initial, calls, handle;
static void kpreempt_disable(void) { depth++; }
static void kpreempt_enable(void) { assert(depth > 0); depth--; }

static void
softint_schedule(void *cookie)
{
        assert(cookie == &handle);
        assert(depth > 0);
        calls++;
}
''' + helper + r'''

int
main(void)
{
        struct rtw88_net dev = { .softint = &handle };
        struct rtw88_net *net = &dev;

        /* Start in a preemptible worker and in nested contexts. */
        for (initial = 0; initial <= 2; initial++) {
                depth = initial;
                ''' + wake + r'''
                assert(depth == initial);
                assert(calls == initial + 1);
        }
        return 0;
}
'''

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="rtw88-softint-") as tmp:
    exe = Path(tmp) / "test"
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Werror", "-x", "c",
                    "-", "-o", exe], input=fixture, text=True, check=True)
    raise SystemExit(subprocess.run([exe], cwd=tmp).returncode)
