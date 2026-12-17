#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Check selected libarchive source and native configuration version.

The target compiler and preprocessor check is syntax-only; it does not emit
an object, execute target code, or qualify the target library.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
for name in ('source', 'bmake', 'clang', 'sysroot', 'work-dir'):
    parser.add_argument('--' + name, type=Path, required=True)
parser.add_argument('--target', choices=('aarch64--netbsd', 'x86_64--netbsd'),
                    default='aarch64--netbsd')
args = parser.parse_args()
for path in (args.source, args.bmake, args.clang, args.sysroot, args.work_dir):
    if not path.is_absolute() or not path.exists():
        parser.error('all paths must exist and be absolute')
osroot = Path(__file__).resolve().parents[2]
lib = osroot / 'external/bsd/libarchive'

# A distribution archive can include a list for a different test suite.
with tempfile.TemporaryDirectory(prefix='libarchive-list-', dir=args.work_dir) as tmp:
    root = Path(tmp)
    obj = root / 'obj'
    obj.mkdir()
    source = root / 'source'
    tests = source / 'libarchive/test'
    tests.mkdir(parents=True)
    (source / 'libarchive/archive.h').touch()
    (source / 'tar').mkdir()
    (source / 'tar/bsdtar.c').touch()
    selected = 'DEFINE_TEST(test_selected)\n'
    upstream = 'DEFINE_TEST(test_upstream)\n'
    (tests / 'test_selected.c').write_text(selected)
    (tests / 'list.h').write_text(upstream)
    command = [str(args.bmake), '-m', str(osroot / 'share/mk'),
               '-C', str(osroot / 'tests/lib/libarchive'),
               'NETBSDSRCDIR=' + str(osroot), 'EMBER_LIBARCHIVE_SOURCE=' + str(source),
               'SRCS.h_libarchive=test_selected.c', 'USETOOLS=no']
    env = dict(os.environ, MAKEOBJDIR=str(obj))
    env.pop('MAKEOBJDIRPREFIX', None)
    objdir = subprocess.check_output([*command, '-V', '.OBJDIR'], env=env, text=True)
    assert Path(objdir.strip()).samefile(obj), 'unexpected object directory'
    subprocess.run([*command, 'list.h'], env=env, check=True)
    assert (tests / 'list.h').read_text() == upstream, 'modified the common source'
    assert (obj / 'list.h').is_file(), 'missing local test list'
    assert (obj / 'list.h').read_text() == selected, 'wrong test list'

make = [str(args.bmake), '-m', str(osroot / 'share/mk'), '-C', str(lib / 'lib/libarchive'),
        'NETBSDSRCDIR=' + str(osroot), '-V', '${LIBARCHIVEDIR}']
for value in ('', 'relative/path', '/nonexistent/ember-libarchive-source',
              '/unsafe path', '/unsafe;path'):
    result = subprocess.run([*make, 'EMBER_LIBARCHIVE_SOURCE=' + value], capture_output=True, text=True)
    assert result.returncode != 0 and 'EMBER_LIBARCHIVE_SOURCE' in result.stderr, value
result = subprocess.run([*make, 'EMBER_LIBARCHIVE_SOURCE=' + str(args.source)],
                        capture_output=True, text=True, check=True)
assert result.stdout.strip() == str(args.source)
frontend = [str(args.bmake), '-m', str(osroot / 'share/mk'), '-C', str(lib / 'lib/libarchive_fe'),
            'NETBSDSRCDIR=' + str(osroot), 'EMBER_LIBARCHIVE_SOURCE=' + str(args.source),
            '-V', '${CPPFLAGS}']
result = subprocess.run(frontend, capture_output=True, text=True, check=True)
assert '-I' + str(args.source / 'libarchive') in result.stdout.split(), 'frontend misses libarchive headers'
configure = (args.source / 'configure.ac').read_text()
strings = re.findall(r'^m4_define\(\[LIBARCHIVE_VERSION_S\],\[([0-9]+\.[0-9]+\.[0-9]+)\]\)$', configure, re.M)
numbers = re.findall(r'^m4_define\(\[LIBARCHIVE_VERSION_N\],\[([0-9]+)\]\)$', configure, re.M)
assert len(strings) == len(numbers) == 1, 'ambiguous prepared libarchive version'
version, number = strings[0], int(numbers[0])
major, minor, patch = map(int, version.split('.'))
assert number == major * 1000000 + minor * 1000 + patch
header = (args.source / 'libarchive/archive.h').read_text()
assert re.search(r'^#define\s+ARCHIVE_VERSION_NUMBER\s+' + str(number) + r'$', header, re.M)
assert re.search(r'^#define\s+ARCHIVE_VERSION_ONLY_STRING\s+"' + re.escape(version) + r'"$', header, re.M)
config = lib / 'include/config_netbsd.h'
macros = {'BSDCAT_VERSION_STRING': version, 'BSDCPIO_VERSION_STRING': version,
          'BSDTAR_VERSION_STRING': version, 'BSDUNZIP_VERSION_STRING': version,
          'LIBARCHIVE_VERSION_NUMBER': str(number), 'LIBARCHIVE_VERSION_STRING': version,
          'PACKAGE_STRING': 'libarchive ' + version, 'PACKAGE_VERSION': version, 'VERSION': version}
source = '#include "config_netbsd.h"\n#include <archive.h>\n'
source += f'#if ARCHIVE_VERSION_NUMBER != {number}\n#error wrong source version\n#endif\n'
for name, value in macros.items():
    source += f'_Static_assert(__builtin_strcmp({name}, "{value}") == 0, "{name}");\n'
with tempfile.TemporaryDirectory(prefix='libarchive-version-', dir=args.work_dir) as temp:
    temp = Path(temp)
    test = temp / 'version.c'
    test.write_text(source)
    flags = [str(args.clang), '--target=' + args.target, '--sysroot=' + str(args.sysroot),
             '-std=c11', '-Wall', '-Werror', '-I' + str(lib / 'include'),
             '-I' + str(args.source / 'libarchive'), '-fsyntax-only', str(test)]
    subprocess.run(flags, check=True)
    # Prove the same compiler rejects stale native metadata.
    broken = temp / 'include'
    broken.mkdir()
    (broken / 'config_netbsd.h').write_text(config.read_text().replace('"' + version + '"', '"0.0.0"', 1))
    flags[flags.index('-I' + str(lib / 'include'))] = '-I' + str(broken)
    result = subprocess.run(flags, capture_output=True, text=True)
    assert result.returncode != 0 and 'static assertion' in result.stderr
print('libarchive selected source and target version consistency: PASS')
