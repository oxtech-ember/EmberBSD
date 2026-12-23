#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD, AI-assisted.
"""Run the production A133 display match against host device-tree doubles."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

tools = Path(__file__).resolve().parent
root = tools.parents[1]
driver = (root / "sys/arch/arm/sunxi/sun50i_a133_drm.c").read_text()
index = re.search(r"^#define\s+A133_TCON_REG_INDEX\s+\d+", driver, re.M)
start = driver.index("static int\na133_match(")
end = driver.index("static void\na133_attach(", start)
with tempfile.TemporaryDirectory(prefix="a133-drm-match-") as tmp:
    output = Path(tmp)
    (output / "match.c").write_text(index.group(0) + "\n" + driver[start:end])
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
        ["-std=c11", "-Wall", "-Wextra", "-Werror"] +
        shlex.split(os.environ.get("A733_DRM_CFLAGS", "")) +
        ["-I" + tmp, str(tools / "a133-drm-match-contract.c"),
         "-o", str(output / "contract")], check=True)
    subprocess.run(shlex.split(os.environ.get("TEST_RUNNER", "")) +
        [str(output / "contract")], check=True)
