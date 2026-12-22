#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted. Actual KMS buffer contract.
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
sys.dont_write_bytecode = True


def section(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]


def main():
    tools = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path,
        default=tools.parents[1] / "sys/arch/arm/sunxi/sun60i_a733_drm.c")
    args = parser.parse_args()
    text = args.source.read_text()
    framebuffer = section(text, "static void\na733_fb_destroy", "\nstruct drm_gem_cma_object *\na733_drm_alloc_cma")
    mmap = section(text, "static int\na733_prime_mmap", "/* One pixel more in each line")
    refresh = section(text, "/* One pixel more in each line", "\nstatic struct drm_driver")
    with tempfile.TemporaryDirectory(prefix="a733-drm-buffer-") as tmp:
        work = Path(tmp)
        (work / "buffer.c").write_text(framebuffer + mmap + refresh)
        header = tools.parents[1] / "sys/external/bsd/drm2/include/drm/ember_drm_refresh.h"
        (work / "ember_drm_refresh.h").write_text("".join(
            line for line in header.read_text().splitlines(keepends=True)
            if not line.startswith("#include ")))
        for name in ("sun60i_a733_de352.h", "sun60i_a733_de352.c"):
            source = (tools.parents[1] / "sys/arch/arm/sunxi" / name).read_text()
            (work / name).write_text("".join(
                line for line in source.splitlines(keepends=True)
                if not line.startswith(("#include ", "__KERNEL_RCSID("))))
        command = (shlex.split(os.environ.get("CC", "cc")) +
            ["-std=c11", "-Wall", "-Wextra", "-Werror"] +
            shlex.split(os.environ.get("A733_DRM_CFLAGS", "")) +
            ["-I" + str(work), str(tools / "a733-drm-buffer-contract.c"),
             "-o", str(work / "contract")])
        subprocess.run(command, check=True)
        subprocess.run(shlex.split(os.environ.get("TEST_RUNNER", "")) +
                       [str(work / "contract")], check=True)


if __name__ == "__main__":
    main()
