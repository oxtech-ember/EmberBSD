#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Write a content digest manifest, reusing hashes for unchanged files."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import tempfile


def identity(path):
    info = path.stat()
    if not stat.S_ISREG(info.st_mode):
        raise ValueError(f"dependency is not a regular file: {path}")
    return [info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns,
            info.st_ctime_ns]


def digest(path, before):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(block)
    after = identity(path)
    if after != before:
        raise ValueError(f"dependency changed while hashing: {path}")
    return value.hexdigest()


def write_atomic(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix='.' + path.name + '.', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        try:
            os.unlink(temporary)
        except FileNotFoundError:
            pass


def checksum(files):
    return hashlib.sha256(json.dumps(files, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('dependencies', nargs='+', type=Path)
    args = parser.parse_args()
    try:
        previous = json.loads(args.cache.read_text())
        if not isinstance(previous, dict) or previous.get('format') != 'gnu-dependency-digests-v1':
            previous = {}
        files = previous.get('files', {})
        if not isinstance(files, dict) or previous.get('checksum') != checksum(files):
            files = {}
    except (OSError, ValueError):
        files = {}

    current = {}
    rows = []
    for path in args.dependencies:
        name = str(path)
        before = identity(path)
        cached = files.get(name)
        value = cached.get('sha256') if isinstance(cached, dict) and cached.get('identity') == before else None
        if not isinstance(value, str) or len(value) != 64 or any(ch not in '0123456789abcdef' for ch in value):
            value = digest(path, before)
        elif identity(path) != before:
            raise ValueError(f"dependency changed while checking: {path}")
        current[name] = {'identity': before, 'sha256': value}
        rows.append({'path': name, 'sha256': value})

    output = (json.dumps(rows, sort_keys=True, separators=(',', ':')) + '\n').encode()
    cache = (json.dumps({'format': 'gnu-dependency-digests-v1', 'files': current, 'checksum': checksum(current)},
                        sort_keys=True, separators=(',', ':')) + '\n').encode()
    write_atomic(args.output, output)
    if files != current:
        write_atomic(args.cache, cache)


if __name__ == '__main__':
    main()
