#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the production station join rules: the AUTH branch of
ieee80211_newstate() and the departure in ieee80211_sta_join().

Origin: EmberBSD (AI-assisted).  The checks run copies of the production
code with fixture doubles; they do not establish driver or radio behavior.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


def between(source, start, end):
    first = source.index(start)
    return source[first:source.index(end, first)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--cflags", default=os.environ.get(
        "STA_TEST_CFLAGS", os.environ.get("CFLAGS", "")))
    args = parser.parse_args()
    owner = Path(__file__).resolve().parent.parent
    proto = (owner / "ieee80211_proto.c").read_text()
    auth = between(proto,
                   "\tcase IEEE80211_S_AUTH:\n\t\tif (ieee80211_sae_active(ic))",
                   "\tcase IEEE80211_S_ASSOC:\n\t\tswitch (ostate) {")
    node = (owner / "ieee80211_node.c").read_text()
    join = re.search(r"(?m)^int\nieee80211_sta_join\([\s\S]+?^\}", node)
    if join is None:
        raise ValueError("Missing production function: ieee80211_sta_join")
    fixture = (owner / "tests/sta-join.c").read_text()
    fixture = fixture.replace("/* PRODUCTION AUTH */", auth)
    fixture = fixture.replace("/* PRODUCTION JOIN */", join.group(0))
    with tempfile.TemporaryDirectory(prefix="sta-join.") as directory:
        work = Path(directory)
        check = work / "sta-join.c"
        check.write_text(fixture)
        command = shlex.split(args.cc) + ["-std=c99", "-Wall", "-Wextra",
                                          "-Werror", "-Wno-unused-parameter"]
        command += shlex.split(args.cflags)
        command += [str(check), "-o", str(work / "sta-join")]
        subprocess.run(command, check=True)
        runner = shlex.split(os.environ.get("TEST_RUNNER", ""))
        subprocess.run(runner + [str(work / "sta-join")], check=True)


if __name__ == "__main__":
    main()
