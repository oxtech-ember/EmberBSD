#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Check prepared source refresh ownership for libraries and boot programs."""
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

tdb = contract["sources"]["EMBER_TDB_SOURCE"]
assert tdb["producer_dirs"] == ["external/bsd/tdb/lib"]
assert tdb["header_prefixes"] == ["usr/include/tdb.h"]
assert tdb["consumer_dirs"] == ["external/bsd/ppp/usr.sbin/pppd"]
assert set(tdb["linked_names"]) == {"libtdb.a", "libtdb.so", "libtdb.so.1"}
assert "native_producer_dirs" not in tdb
assert contract["nested_object_owners"]["external/bsd/tdb/lib/waf-build"] == "external/bsd/tdb/lib"
tdb_makefile = (source / "external/bsd/tdb/lib/Makefile").read_text()
pppd_makefile = (source / "external/bsd/ppp/usr.sbin/pppd/Makefile").read_text()
assert re.search(r"(?m)^INCS=\s+tdb\.h\s*$", tdb_makefile)
assert "${LIBDIR}/libtdb.so.1" in tdb_makefile and "${LIBDIR}/libtdb.so" in tdb_makefile
assert "-ltdb" in pppd_makefile and "${DESTDIR}${LIBDIR}/libtdb.a" in pppd_makefile

tdb_paths = subprocess.check_output([
    "git", "-C", str(source), "grep", "-lzE",
    "-e", r"(^|[^a-zA-Z0-9_])-ltdb([^a-zA-Z0-9_]|$)", "--",
    "Makefile*", "*/Makefile*", ":(exclude)share/**", ":(exclude)**/Makefile*.inc",
    *(":(exclude)**/" + name + "/**" for name in ("dist", "tests", "test", "TEST"))])
tdb_consumers = {pathlib.PurePosixPath(path.decode()).parent.as_posix()
                 for path in tdb_paths.split(b"\0") if path}
assert tdb_consumers == set(tdb["consumer_dirs"]), (
    "TDB consumer coverage differs", sorted(tdb_consumers), tdb["consumer_dirs"])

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
    owners = (set(entry["producer_dirs"]) | consumers | {"lib/libedit/readline"} |
              set(tdb["producer_dirs"]) | set(tdb["consumer_dirs"]))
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
    tdb_consumer = obj / "external/bsd/ppp/usr.sbin/pppd/tdb.d"
    tdb_consumer.write_text("pppd.o: /tmp/dest/usr/include/tdb.h\n")
    waf = obj / "external/bsd/tdb/lib/waf-build"
    waf.mkdir()
    (waf / "build.ninja").touch()
    nested = []
    tdb_planned = set(prepared_refresh.plan(osroot, obj, ["tdb"], nested_outputs=nested,
                                            archive_members=lambda _: []))
    expected_tdb = set(tdb["producer_dirs"]) | set(tdb["consumer_dirs"])
    assert tdb_planned == expected_tdb, tdb_planned
    assert nested == [str(waf)], nested

    # Each acorn32 boot program builds libriscos under its own object directory.
    acorn = base / "acorn"
    programs = {"sys/arch/acorn32/stand/" + name for name in ("boot32", "nbfs")}
    outputs = {acorn / name / "lib/riscos" for name in programs}
    for directory in outputs:
        directory.mkdir(parents=True)
        (directory / "devopen.o").write_bytes(b"object without a dependency file")
    nested = []
    planned = set(prepared_refresh.plan(source, acorn, ["libedit"], nested_outputs=nested))
    assert planned == programs, planned
    assert set(nested) == {str(path) for path in outputs}, nested
print("prepared source refresh contracts PASS")
