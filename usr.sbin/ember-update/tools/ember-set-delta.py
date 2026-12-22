#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Make the delta index and pack of one OS set.

The index describes the uncompressed tar stream of the set.  The pack holds
each file of the set as a zstd frame, and patches from the files of earlier
sets.  usr.sbin/ember-update/setdelta.h defines the format.  The publisher
adds both outputs to the release of the set as ID-delta-index and
ID-delta-pack artifacts.

The outputs depend only on the inputs and the zstd version.
"""

import argparse
import concurrent.futures
import gzip
import hashlib
import io
import json
import lzma
import os
import re
import struct
import subprocess
import tarfile
import tempfile
from pathlib import Path

MAGIC = b'EBSDLT1\n'
MAX_FILE = 128 << 20
# The device holds the old and the new file of a patch in memory.
MAX_PATCHED = 64 << 20
MAX_SOURCES = 255


def sha256(data):
    return hashlib.sha256(data).digest()


def expand(data):
    if data[:6] == b'\xfd7zXZ\x00':
        return lzma.decompress(data)
    if data[:2] == b'\x1f\x8b':
        return gzip.decompress(data)
    return data


def files(tar):
    """Yield the name, data offset and size of each file that has data."""
    with tarfile.open(fileobj=io.BytesIO(tar), mode='r:') as archive:
        for member in archive:
            # A sparse member stores a map instead of the file.  Keep it literal.
            if member.isreg() and member.size and not member.issparse():
                yield member.name, member.offset_data, member.size


def stem(name):
    """The name of a shared library without its version."""
    return re.sub(r'\.so(\.[0-9]+)+$', '.so', name)


class Old:
    def __init__(self, path):
        tar = expand(Path(path).read_bytes())
        self.by_name, self.by_sha, self.by_stem = {}, {}, {}
        for name, offset, size in files(tar):
            data = tar[offset:offset + size]
            digest = sha256(data)
            self.by_name[name] = (digest, data)
            self.by_sha.setdefault(digest, name)
            if stem(name) != name:
                self.by_stem[stem(name)] = name

    def source(self, name, digest):
        """A local file that can give this content: (name, sha, data or None)."""
        if name in self.by_name:
            old, data = self.by_name[name]
            return None if old == digest else (name, old, data)
        if digest in self.by_sha:
            return self.by_sha[digest], digest, None
        other = self.by_stem.get(stem(name))
        if other:
            old, data = self.by_name[other]
            return other, old, data
        return None


def compress(work, level, data, prefix=None):
    with tempfile.TemporaryDirectory(dir=work) as directory:
        source = Path(directory) / 'data'
        source.write_bytes(data)
        command = ['zstd', '-q', f'-{level}', '--long=27', '-c']
        if prefix is not None:
            reference = Path(directory) / 'prefix'
            reference.write_bytes(prefix)
            command.append(f'--patch-from={reference}')
        return subprocess.run(command + [str(source)], check=True, stdout=subprocess.PIPE).stdout


def build(new, olds, level=19, block_size=32768, jobs=None):
    """Return the index, the pack and their description."""
    archive = Path(new).read_bytes()
    tar = expand(archive)
    olds = [Old(path) for path in olds]
    members, contents, patches = [], {}, {}
    for name, offset, size in files(tar):
        if size > MAX_FILE:
            raise SystemExit(f'{name}: too large for a delta ({size} bytes)')
        data = tar[offset:offset + size]
        digest = sha256(data)
        contents[digest] = data
        sources = []
        for old in olds:
            found = old.source(name, digest)
            if found is None:
                continue
            source, from_digest, from_data = found
            if (source, from_digest) not in [(s, d) for s, d in sources]:
                sources.append((source, from_digest))
            if from_digest != digest and max(size, len(from_data)) <= MAX_PATCHED:
                patches.setdefault((from_digest, digest), from_data)
        members.append((name, offset, size, digest, sources[:MAX_SOURCES]))

    # A file that an earlier set does not have unchanged is wanted first.
    changed = {digest for name, _, _, digest, _ in members
               if not olds or any(old.by_name.get(name, (None,))[0] != digest for old in olds)}
    with tempfile.TemporaryDirectory() as work, \
            concurrent.futures.ThreadPoolExecutor(jobs or os.cpu_count()) as pool:
        whole = dict(zip(contents, pool.map(lambda d: compress(work, level, contents[d]), contents)))
        made = dict(zip(patches, pool.map(
            lambda k: compress(work, level, contents[k[1]], patches[k]), patches)))

        pack = bytearray()
        patch_at, whole_at = {}, {}
        # Patches from one set are adjacent, so a device reads them together.
        for old in olds:
            known = {d for d, _ in old.by_name.values()}
            for key, frame in made.items():
                if key not in patch_at and key[0] in known and len(frame) < len(whole[key[1]]):
                    patch_at[key] = (len(pack), len(frame))
                    pack += frame
        # A bad patch block must not take the whole files with it.
        pack += bytes(-len(pack) % block_size)
        for digest in sorted(contents, key=lambda d: d not in changed):
            whole_at[digest] = (len(pack), len(whole[digest]))
            pack += whole[digest]

        blocks = [sha256(pack[i:i + block_size]) for i in range(0, len(pack), block_size)]
        index = bytearray(MAGIC)
        index += sha256(archive)
        index += struct.pack('<Q', len(tar)) + sha256(tar)
        index += struct.pack('<QII', len(pack), block_size, len(blocks))
        index += b''.join(blocks)

        def literal(start, end):
            while start < end:
                part = min(end - start, 1 << 24)
                index.extend(b'L' + struct.pack('<I', part) + tar[start:start + part])
                start += part

        position, patched = 0, 0
        for name, offset, size, digest, sources in members:
            literal(position, offset)
            position = offset + size
            encoded = name.encode('utf-8', 'surrogateescape')
            index += b'F' + struct.pack('<H', len(encoded)) + encoded
            index += struct.pack('<Q', size) + digest
            index += struct.pack('<QI', *whole_at[digest])
            usable = []
            for source, from_digest in sources:
                if from_digest == digest:
                    usable.append((source, from_digest, (0, 0)))
                elif (from_digest, digest) in patch_at:
                    usable.append((source, from_digest, patch_at[from_digest, digest]))
            patched += bool(usable)
            index += struct.pack('<B', len(usable))
            for source, from_digest, at in usable:
                encoded = source.encode('utf-8', 'surrogateescape')
                index += struct.pack('<H', len(encoded)) + encoded + from_digest
                index += struct.pack('<QI', *at)
        literal(position, len(tar))
        index += b'E'
        packed_index = compress(work, level, bytes(index))

    description = {
        'set': {'size': len(archive), 'sha256': hashlib.sha256(archive).hexdigest()},
        'index': {'size': len(packed_index), 'sha256': hashlib.sha256(packed_index).hexdigest(),
                  'unpacked_size': len(index)},
        'pack': {'size': len(pack), 'sha256': hashlib.sha256(pack).hexdigest(),
                 'unpacked_size': len(tar)},
        'files': len(members), 'with_sources': patched,
        'patch_bytes': sum(length for _, length in patch_at.values()),
    }
    return packed_index, bytes(pack), description


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('set', help='the OS set archive (.tar.xz)')
    parser.add_argument('--old', action='append', default=[],
                        help='an earlier archive of the same set; newest first')
    parser.add_argument('--index', required=True, help='output delta index')
    parser.add_argument('--pack', required=True, help='output delta pack')
    parser.add_argument('--level', type=int, default=19)
    parser.add_argument('--block-size', type=int, default=32768)
    parser.add_argument('--jobs', type=int)
    args = parser.parse_args()
    index, pack, description = build(args.set, args.old, args.level, args.block_size, args.jobs)
    Path(args.index).write_bytes(index)
    Path(args.pack).write_bytes(pack)
    print(json.dumps(description, indent=2))


if __name__ == '__main__':
    main()
