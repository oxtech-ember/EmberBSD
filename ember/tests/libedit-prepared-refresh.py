#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Check libedit refresh ownership and its recursive readline build."""
import argparse
import json
import pathlib
import re
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--sdk-source", type=pathlib.Path, required=True)
args = parser.parse_args()
source = pathlib.Path(__file__).resolve().parents[2]
contract_path = source / "share/mk/prepared-source-refresh.json"
sys.path.insert(0, str(args.sdk_source / "src"))
from emberbsd_sdk import prepared_refresh

contract = json.loads(contract_path.read_text())
entry = contract["sources"]["EMBER_LIBEDIT_SOURCE"]
consumers = set(entry["consumer_dirs"])
assert entry["producer_dirs"] == ["lib/libedit"]
assert entry["header_prefixes"] == ["usr/include/histedit.h", "usr/include/readline/"]
assert set(entry["linked_names"]) == {"libedit.a", "libedit.so", "libedit.so.3"}
assert consumers.isdisjoint({"bin", "lib", "sbin", "usr.bin", "usr.sbin"})
assert not any("gdb.old" in path for path in consumers)

# Every active Makefile owner that links libedit is covered. Ignore upstream
# dist trees, tests, the retired gdb tree, and shared make rules.
paths = subprocess.check_output([
    "git", "-C", str(source), "grep", "-lzE",
    "-e", r"(^|[^a-zA-Z0-9_])(-ledit|LIBEDIT)([^a-zA-Z0-9_]|$)", "--",
    "Makefile*", "*/Makefile*", ":(exclude)share/**", ":(exclude)**/Makefile*.inc",
    *(":(exclude)**/" + name + "/**" for name in ("dist", "tests", "test", "TEST", "gdb.old"))])
found = {pathlib.PurePosixPath(path.decode()).parent.as_posix() for path in paths.split(b"\0") if path}
assert found == consumers, ("libedit consumer coverage differs", sorted(found - consumers), sorted(consumers - found))

owner = (source / "lib/libedit/Makefile").read_text()
readline = (source / "lib/libedit/readline/Makefile").read_text()
assert ".include <bsd.lib.mk>" in owner and ".include <bsd.subdir.mk>" in owner
assert re.search(r"(?m)^SUBDIR=\s+readline\s*$", owner)
assert "INCSYMLINKS" in readline and "history.h" in readline and "INCSDIR" in readline

# Exercise the normal planner with the real contract and only scoped owners.
with tempfile.TemporaryDirectory() as tmp:
    base = pathlib.Path(tmp)
    osroot, obj = base / "os", base / "obj"
    target_contract = osroot / prepared_refresh.CONTRACT
    target_contract.parent.mkdir(parents=True)
    target_contract.write_text(json.dumps(contract))
    owners = set(entry["producer_dirs"]) | consumers | {"lib/libedit/readline"}
    for name in owners | {"bin/other", "bin/headers"}:
        (osroot / name / "Makefile").parent.mkdir(parents=True, exist_ok=True)
        (osroot / name / "Makefile").touch()
        target = obj / name
        target.mkdir(parents=True, exist_ok=True)
        (target / "keep.o").write_bytes(b"object")
        (target / "keep.d").write_text("keep.o: main.c\n")
    dep = obj / "bin/headers/keep.d"
    dep.write_text("readline.o: /tmp/dest/usr/include/readline/readline.h\n")
    planned = set(prepared_refresh.plan(osroot, obj, ["libedit"]))
    assert planned == consumers | {"lib/libedit", "bin/headers"}, planned
print("libedit scoped refresh contract PASS")
