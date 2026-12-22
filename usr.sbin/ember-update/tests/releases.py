#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the delta of each set of a real release, and measure it.

    releases.py DRIVER TOOL WORK NEW OLD [OLDER ...]

NEW, OLD and OLDER are directories that hold SET.tar.xz files.  The script
extracts OLD into a tree that stands for the running system.  For each set of
NEW with a set of the same name in OLD it makes the delta, rebuilds the tar
stream with DRIVER and compares its SHA-256 with the released stream.  So the
check covers the order, owners, flags, links and extended records of the tar.
Run it as root, else the tree does not keep files that only root can read.

It prints one JSON line for each set, with sizes in bytes and the peak
resident memory of DRIVER in KiB, as BSD time(1) reports it.
"""

import gzip
import hashlib
import importlib.util
import json
import lzma
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path


def stream_sha(opener, path):
    digest, size = hashlib.sha256(), 0
    with opener(path, 'rb') as stream:
        while block := stream.read(1 << 20):
            digest.update(block)
            size += len(block)
    return digest.hexdigest(), size


def main():
    driver, tool_path, work, new, *olds = sys.argv[1:]
    spec = importlib.util.spec_from_file_location('ember_set_delta', tool_path)
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    work, new, olds = Path(work), Path(new), [Path(old) for old in olds]
    root = work / 'root'
    shutil.rmtree(work, ignore_errors=True)
    root.mkdir(parents=True)
    for archive in sorted(olds[0].glob('*.tar.xz')):
        subprocess.run(['tar', '-xpf', archive.resolve()], cwd=root, check=True)

    failed = 0
    for archive in sorted(new.glob('*.tar.xz')):
        name = archive.name[:-len('.tar.xz')]
        sources = [old / archive.name for old in olds if (old / archive.name).exists()]
        if not sources or sources[0].parent != olds[0]:
            continue
        start = time.monotonic()
        index, pack, description = tool.build(archive, sources)
        made = time.monotonic() - start
        (work / 'index').write_bytes(index)
        (work / 'pack').write_bytes(pack)
        output, cache = work / 'out.tar.gz', work / 'cache'
        output.unlink(missing_ok=True)
        shutil.rmtree(cache, ignore_errors=True)
        # time(1) is small: the peak that it reports is the peak of DRIVER.  A
        # direct child would start with the large peak of this script.
        start = time.monotonic()
        run = subprocess.run(
            ['/usr/bin/time', '-l', driver, work / 'index', work / 'pack',
             description['set']['sha256'], str(description['set']['size']), name, root,
             cache, output, 'none'], capture_output=True, text=True, check=True)
        applied = time.monotonic() - start
        peak = int(re.search(r'(\d+)\s+maximum resident set size', run.stderr).group(1))
        stats = dict(item.split('=') for item in run.stdout.split())
        wanted = stream_sha(lzma.open, archive)
        row = {'set': name, 'full': description['set']['size'], 'index': len(index),
               'pack': len(pack), 'patches': description['patch_bytes'],
               'files': description['files'], 'tar': wanted[1],
               'generate_seconds': round(made), 'apply_seconds': round(applied, 1),
               'peak_kib': peak,
               **{key: int(value) for key, value in stats.items()}}
        if row['result'] == 1:
            row['output'] = output.stat().st_size
            row['identical'] = stream_sha(gzip.open, output) == wanted
            failed += not row['identical']
        print(json.dumps(row), flush=True)
    if failed:
        raise SystemExit(f'{failed} rebuilt streams differ from the release')


main()
