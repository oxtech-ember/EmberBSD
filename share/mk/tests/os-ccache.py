#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Check target cache hits and path identity with a real compiler."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
for option in ('host-prefix', 'work-dir'):
    parser.add_argument('--' + option, type=Path, required=True)
args = parser.parse_args()
mk = Path(__file__).resolve().parents[1]
tools = args.host_prefix / 'bin'
cache = tools / 'ccache'


def stats(env):
    result = subprocess.check_output([cache, '--print-stats'], env=env, text=True)
    return {key: int(value) for key, value in (line.split() for line in result.splitlines())}


with tempfile.TemporaryDirectory(dir=args.work_dir) as tmp:
    root = Path(tmp).resolve()
    source = root / 'source'
    source.mkdir()
    (source / 'sub').mkdir()
    env = dict(PATH=str(tools), HOME=str(root), CCACHE_DIR=str(root / 'cache'),
               CCACHE_COMPILERTYPE='clang', LC_ALL='C')
    fixture = root / 'target.mk'
    fixture.write_text('''MKREPRO= yes
EMBER_COMPILER_FAMILY= clang
_BSD_OWN_MK_= 1
MACHINE_MIPS64= no
MACHINE_CPU= aarch64
MKSTRIPSYM= no
ACTIVE_CC= clang
ACTIVE_CXX= clang
_NOWERROR= no
.include <sys.mk>
CFLAGS= -g -O2
CXXFLAGS= -g -O2
CPPFLAGS= -I${.OBJDIR}/inc
.include <bsd.sys.mk>
generated.o: ${.OBJDIR}/generated.c
\t${COMPILE.c} ${.ALLSRC} -o generated.o
parent.o: ${NETBSDSRCDIR}/sub/../unit.c
\t${COMPILE.c} ${.ALLSRC} -o parent.o
build: generated.o parent.o
\t${COMPILE.c} ${NETBSDSRCDIR}/unit.c -o unit.o
\t${COMPILE.cc} ${NETBSDSRCDIR}/unit.cc -o other.o
''')
    for suffix in ('c', 'cc'):
        path = source / ('unit.' + suffix)
        path.write_text('#include <gen.h>\nconst char *name = __FILE__;\nint value(void) { return VALUE; }\n')
        os.utime(path, (100, 100))

    for context in ('first', 'second'):
        obj = root / context
        cwd = obj / 'lib/foo'
        inc = cwd / 'inc'
        inc.mkdir(parents=True)
        generated = cwd / 'generated.c'
        generated.write_text('#include "local.h"\nconst char *file = __FILE__;\n')
        local = cwd / 'local.h'
        local.write_text('const int generated_value = 42;\n')
        for item in (generated, local):
            os.utime(item, (100, 100))
        header = inc / 'gen.h'
        header.write_text('const char *generated = __FILE__;\n#define VALUE 7\n')
        os.utime(header, (100, 100))
        cmd = [tools / 'bmake', '-r', '-m', mk, '-f', fixture, 'build',
               'NETBSDSRCDIR=' + str(source), 'NETBSDOBJDIR=' + str(obj),
               'HOST_SH=' + str(tools / 'mksh'), 'EMBER_NATIVE_TOOLS=' + str(tools),
               'CC=' + str(tools / 'clang') + ' --target=aarch64--netbsd',
               'CXX=' + str(tools / 'clang++') + ' --target=aarch64--netbsd']

        def build(settings):
            (cwd / 'generated.o').unlink(missing_ok=True)
            (cwd / 'parent.o').unlink(missing_ok=True)
            subprocess.run(cmd, cwd=cwd, env=settings, check=True, stdout=subprocess.DEVNULL)
            return [(cwd / name).read_bytes() for name in ('unit.o', 'other.o', 'generated.o', 'parent.o')]

        direct = build(env)
        cached = dict(env, EMBER_CCACHE=str(cache), CCACHE_BASEDIR=os.pathsep.join(map(str, (source, obj))),
                      EMBER_CCACHE_SRC_FROM_OBJ=os.path.relpath(source, obj))
        if build(cached) != direct or any(os.fsencode(root) in data for data in direct):
            raise SystemExit('cache changed target objects or retained a local path')
    counts = stats(env)
    if counts['direct_cache_hit'] != 4 or counts['cache_miss'] != 4:
        raise SystemExit('expected four direct cache hits in the second object tree')
    header.write_text('#define VALUE 8\n')
    if build(cached) == direct:
        raise SystemExit('the cache ignored a change to a generated header')
print('PASS: direct C and C++ cache hits with identical debug information')
