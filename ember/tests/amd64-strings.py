#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Build the static amd64 libc comparison with an existing SDK OS tool set."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def build(host, tools, output):
    source = Path(__file__).resolve().parents[2]
    binary = host / 'bin'
    env = dict(PATH=os.pathsep.join(map(str, (binary, host / 'gnu/bin'))), LC_ALL='C')
    with tempfile.TemporaryDirectory(dir=output.parent, prefix='strings-') as tmp:
        obj = Path(tmp)
        env['HOME'] = tmp
        make = [tools / 'bin/nbmake-amd64', '-C', source / 'lib/libc',
                f'NETBSDSRCDIR={source}', f'MAKEOBJDIR={obj}']
        info = subprocess.check_output(
            [*make, '-v', '.OBJDIR', '-v', 'MACHINE_ARCH', '-v', 'DESTDIR'],
            cwd=tmp, env=env, text=True).splitlines()
        if (len(info) != 3 or Path(info[0]).resolve() != obj or
                info[1] != 'x86_64' or not Path(info[2]).is_absolute() or
                not (Path(info[2]) / 'usr/lib/libc.a').is_file()):
            raise SystemExit('expected an amd64 OS wrapper with a sysroot and private objects')

        def run(*args):
            subprocess.run(args, cwd=tmp, env=env, check=True)

        # Use the libc build rules for the generated assembly and the C wrapper.
        ops = ('strlen', 'strcpy', 'stpcpy')
        run(*make, *(f'{op}_simd.pico' for op in ops))
        cc = [binary / 'clang', '--no-default-config', '--target=x86_64--netbsd',
              f'--sysroot={info[2]}', '-O2', '-fno-builtin']
        rename = binary / 'llvm-objcopy'
        objects = []
        for op in ops:
            # Keep the internal call from strcpy to __stpcpy in the same variant.
            run(rename, '--redefine-sym', f'{op}=vector_{op}',
                '--redefine-sym', '__stpcpy=vector_stpcpy_impl',
                f'{op}_simd.pico', f'vector_{op}.o')
            objects.append(f'vector_{op}.o')
            if op == 'stpcpy':
                continue
            original = source / f'common/lib/libc/arch/x86_64/string/{op}.S'
            run(*cc, '-fPIC', '-DPIC', '-D_LIBC', '-D_LIBC_INTERNAL',
                '-c', original, '-o', f'{op}.pico')
            run(rename, '--redefine-sym', f'{op}=integer_{op}',
                f'{op}.pico', f'integer_{op}.o')
            objects.append(f'integer_{op}.o')
        run(*cc, f'-B{binary}', '-fuse-ld=lld', '-static', '-Werror', '-Wall', '-Wextra',
            Path(__file__).with_suffix('.c').resolve(), *objects, '-o', 'compare')
        (obj / 'compare').replace(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host-prefix', required=True, type=Path)
    parser.add_argument('--tools', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    try:
        build(args.host_prefix.resolve(), args.tools.resolve(), args.output.absolute())
    except (OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')


if __name__ == '__main__':
    main()
