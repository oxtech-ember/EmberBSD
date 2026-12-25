#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check how many pages tmpfs regards as available, with the kernel code."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--source', required=True, type=Path)
p.add_argument('--host-prefix', required=True, type=Path)
p.add_argument('--work', required=True, type=Path)
a = p.parse_args()
host = a.host_prefix.resolve(strict=True)
cc = (host / 'bin/clang').resolve(strict=True)
ld = host / 'bin' / ('ld64.lld' if sys.platform == 'darwin' else 'ld.lld')
if not cc.is_relative_to(host) or not ld.resolve(strict=True).is_relative_to(host):
    p.error('compiler and linker must resolve within host prefix')
env = dict(os.environ, PATH=os.pathsep.join((str(host / 'bin'), str(host / 'gnu/bin'))))

code = (a.source / 'sys/fs/tmpfs/tmpfs_mem.c').read_text()
start = code.index('size_t\ntmpfs_mem_info(bool total)')
function = code[start:code.index('\n}\n', start) + 3]
program = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define PAGE_SHIFT 12
enum { CPU_COUNT_EXECPAGES, CPU_COUNT_FILECLEAN, CPU_COUNT_FILEDIRTY,
    CPU_COUNT_FILEUNKNOWN };
static struct { int npages, freetarg, swpgavail, swpgonly, wired; } uvmexp;
static int64_t count[4];
static int available;
static int64_t cpu_count_get(int i) { return count[i]; }
static int uvm_availmem(bool cached) { (void)cached; return available; }
''' + function + r'''
int main(void) {
    /* A 16 MB board without swap: most of the cache is program text. */
    uvmexp.npages = 3457; uvmexp.freetarg = 42; uvmexp.wired = 12;
    available = 86; count[CPU_COUNT_EXECPAGES] = 555;
    count[CPU_COUNT_FILECLEAN] = 500; count[CPU_COUNT_FILEDIRTY] = 50;
    count[CPU_COUNT_FILEUNKNOWN] = 46;
    const int reserve = 4 * 42 + 216;
    const size_t start = tmpfs_mem_info(false);
    assert(start == (size_t)(86 + 41 + 555 - reserve - 12));
    /* The page daemon frees text down to the reserve. */
    while (count[CPU_COUNT_EXECPAGES] > reserve) {
        available++; count[CPU_COUNT_EXECPAGES]--; count[CPU_COUNT_FILECLEAN]--;
        assert(tmpfs_mem_info(false) == start);
    }
    /* Text in the reserve does not count. */
    count[CPU_COUNT_EXECPAGES] -= 10; count[CPU_COUNT_FILECLEAN] -= 10;
    assert(tmpfs_mem_info(false) == start);
    /* On a large machine the reserve has a limit. */
    uvmexp.npages = 4000000; uvmexp.freetarg = 1000;
    count[CPU_COUNT_EXECPAGES] += 100000; count[CPU_COUNT_FILECLEAN] += 100000;
    assert(tmpfs_mem_info(false) ==
        (size_t)(available + 41 + count[CPU_COUNT_EXECPAGES] - 4000 - 1280 - 12));
    uvmexp.swpgavail = 1000; uvmexp.swpgonly = 300;
    assert(tmpfs_mem_info(true) == tmpfs_mem_info(false) + 300);
    /* Counters that do not agree for a moment. */
    count[CPU_COUNT_FILECLEAN] = 0; count[CPU_COUNT_EXECPAGES] = 200;
    assert(tmpfs_mem_info(false) == (size_t)(available + 700 - 12));
    uvmexp.wired = 100000;
    assert(tmpfs_mem_info(false) == 0);
    puts("PASS tmpfs memory accounting");
    return 0;
}
'''
a.work.mkdir(parents=True, exist_ok=True)
source, output = a.work / 'tmpfs_mem.c', a.work / 'tmpfs_mem'
source.write_text(program)
command = [cc, f'--ld-path={ld}', '-std=c11', '-Wall', '-Wextra', '-Werror',
           '-Wno-sign-compare', source, '-o', output]
if sys.platform == 'darwin':
    sdk = subprocess.check_output(['/usr/bin/xcrun', '--show-sdk-path'], text=True).strip()
    command[1:1] = ['-isysroot', sdk]
subprocess.run(command, check=True, env=env)
subprocess.run([output], check=True)
