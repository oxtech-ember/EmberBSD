#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the production station join and port-open announcement rule."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess


def function(source, name):
    match = re.search(r"(?m)^void\n" + name + r"\([\s\S]+?^\}", source)
    if match is None:
        raise ValueError(f"Missing production function: {name}")
    return match.group(0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--build-dir", required=True, type=Path,
                        help="Owned output directory; do not share it with another run")
    parser.add_argument("--cflags", default=os.environ.get("CFLAGS", ""))
    args = parser.parse_args()
    owner = Path(__file__).resolve().parent.parent
    netbsd = (owner / "ieee80211_netbsd.c").read_text()
    code = "\n\n".join([function(netbsd, "ieee80211_notify_node_join"),
        function(netbsd, "ieee80211_notify_port_open")])
    fixture = (owner / "tests/port-announce.c").read_text()
    fixture = fixture.replace("/* PRODUCTION */", code)
    args.build_dir.mkdir(parents=True, exist_ok=False)
    check = args.build_dir / "port-announce.c"
    check.write_text(fixture)
    output = args.build_dir / "port-announce"
    command = shlex.split(args.cc) + ["-std=c99", "-Wall", "-Wextra", "-Werror"]
    command += shlex.split(args.cflags) + [str(check), "-o", str(output)]
    subprocess.run(command, check=True)
    subprocess.run([str(output.resolve())], check=True)


if __name__ == "__main__":
    main()
