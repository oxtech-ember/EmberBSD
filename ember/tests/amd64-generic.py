#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD contributors (AI-assisted).
"""Check the amd64 clock rate and device attachments from config(1)."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def check(config, source, name, graphics):
    with tempfile.TemporaryDirectory(prefix="amd64-config-") as out:
        subprocess.run([config, "-s", source, "-b", out, name],
                       cwd=source / "arch/amd64/conf", check=True)
        table = (Path(out) / "ioconf.c").read_text()
        clock = (Path(out) / "opt_hz.h").read_text()
        if not re.search(r"^#define\s+HZ\s+1000\s*$", clock, re.MULTILINE):
            raise SystemExit(f"{name}: expected a 1000 Hz clock")
    rows = re.findall(r'\{\s*"([\w]+)",\s*"([\w]+)",\s*\d+,\s*STAR,', table)
    for driver, attachment, enabled in (
        ("amdgpu", "amdgpu", graphics),
        ("amdgpufb", "amdgpufb", graphics),
        ("rtwce", "rtw88_pci", True),
        ("amdgpio", "amdgpio", True),
    ):
        count = rows.count((driver, attachment))
        if count != int(enabled):
            raise SystemExit(f"{name}: found {count} {driver} attachments, "
                             f"expected {int(enabled)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path, help="path to the host nbconfig")
    args = parser.parse_args()
    host_config = args.config.resolve(strict=True)
    sysdir = Path(__file__).resolve().parents[2] / "sys"
    for kernel in ("GENERIC", "GENERIC_KASLR", "GENERIC_AMDGPU"):
        check(host_config, sysdir, kernel, True)
    for kernel in ("INSTALL", "GENERIC_ARL_DRM618", "GENERIC_ARL_DRM618_DEBUG"):
        check(host_config, sysdir, kernel, False)
