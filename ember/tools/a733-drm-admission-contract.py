#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted. Actual KMS admission contract.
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
    mode = section(text, "bool\na733_drm_mode_matches", "\nstatic void\na733_fb_destroy")
    allocation = section(text, "struct drm_gem_cma_object *\na733_drm_alloc_cma", "\nstatic bool\na733_format")
    with tempfile.TemporaryDirectory(prefix="a733-drm-admission-") as tmp:
        work = Path(tmp)
        atomic = args.source.with_name("sun60i_a733_drm_atomic.c").read_text()
        plane = section(atomic, "/* The display engine scales video", "int\na733_drm_atomic_check")
        (work / "admission.c").write_text(mode + allocation + plane)
        for name in ("sun60i_a733_de352.h", "sun60i_a733_de352.c"):
            source = (tools.parents[1] / "sys/arch/arm/sunxi" / name).read_text()
            (work / name).write_text("".join(
                line for line in source.splitlines(keepends=True)
                if not line.startswith(("#include ", "__KERNEL_RCSID("))))
        command = (shlex.split(os.environ.get("CC", "cc")) +
            ["-std=c11", "-Wall", "-Wextra", "-Werror"] +
            shlex.split(os.environ.get("A733_DRM_CFLAGS", "")) +
            ["-I" + str(work), str(tools / "a733-drm-admission-contract.c"),
             "-o", str(work / "contract")])
        subprocess.run(command, check=True)
        subprocess.run(shlex.split(os.environ.get("TEST_RUNNER", "")) +
                       [str(work / "contract")], check=True)


if __name__ == "__main__":
    main()
