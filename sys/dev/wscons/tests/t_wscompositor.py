#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the bounds of pixel processor requests with the kernel code."""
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
ld = (host / 'bin' / ('ld64.lld' if sys.platform == 'darwin' else 'ld.lld')).resolve(strict=True)
if not cc.is_relative_to(host) or not ld.is_relative_to(host):
    p.error('compiler and linker must resolve within host prefix')
env = dict(os.environ, PATH=os.pathsep.join((str(host / 'bin'), str(host / 'gnu/bin'))))
wscons = a.source / 'sys/dev/wscons'


def cut(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start) + len(last)] + '\n'


header = (wscons / 'wsconsio.h').read_text()
var = (wscons / 'wscompositorvar.h').read_text()
code = (wscons / 'wscompositor.c').read_text()
prefix = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
typedef uint32_t test_paddr_t;
#define paddr_t test_paddr_t
'''
suffix = r'''
#define FB_PA 0x50000000U
#define ONE_PA 0x51000000U
#define TWO_PA 0x52000000U
static const struct wscompositor_area areas[] = {
    { .wa_offset=0, .wa_size=460800, .wa_pa=FB_PA },
    { .wa_offset=462848, .wa_size=524288, .wa_pa=ONE_PA },
    { .wa_offset=462848+524288, .wa_size=524288, .wa_pa=TWO_PA },
};
static struct wscompositor_op out;
static int check(struct wsdisplayio_compose_op op) {
    return wscompositor_translate(&op, areas, 3, &out);
}
int main(void) {
    const uint64_t one=462848, two=462848+524288;
    const struct wsdisplayio_compose_op copy={ .op=WSCOMPOSE_COPY, .width=480,
        .height=480, .src_pitch=480, .dst_pitch=480, .src=one };
    struct wsdisplayio_compose_op op=copy;
    assert(check(op)==0 && out.src==ONE_PA && out.dst==FB_PA &&
        out.width==480 && out.height==480 && out.op==WSCOMPOSE_COPY);
    /* The last pixel of the framebuffer, and one more row or column. */
    op.width=op.height=1; op.dst=460798;
    assert(check(op)==0 && out.dst==FB_PA+460798);
    op.width=2; assert(check(op)==EFAULT);
    op.width=1; op.height=2; assert(check(op)==EFAULT);
    /* The space between the framebuffer and the first piece. */
    op.height=1; op.dst=460800; assert(check(op)==EFAULT);
    op.dst=462846; assert(check(op)==EFAULT);
    /* A picture must not go from one piece into the next. */
    op=copy; op.src=one+524288-460800; assert(check(op)==0);
    op.src+=2; assert(check(op)==EFAULT);
    op.src=two; assert(check(op)==0 && out.src==TWO_PA);
    op.src=two+524288; assert(check(op)==EFAULT);
    op.src=UINT64_MAX-1; assert(check(op)==EFAULT);
    op.src=1ULL<<32; assert(check(op)==EFAULT);
    /* Alignment, sizes and pitches. */
    op=copy; op.src++; assert(check(op)==EINVAL);
    op=copy; op.dst=1; assert(check(op)==EINVAL);
    op=copy; op.width=0; assert(check(op)==EINVAL);
    op=copy; op.height=0; assert(check(op)==EINVAL);
    op=copy; op.width=WSCOMPOSE_MAX_EXTENT+1; assert(check(op)==EINVAL);
    op=copy; op.height=UINT32_MAX; assert(check(op)==EINVAL);
    op=copy; op.src_pitch=479; assert(check(op)==EINVAL);
    op=copy; op.dst_pitch=479; assert(check(op)==EINVAL);
    op=copy; op.dst_pitch=WSCOMPOSE_MAX_PITCH+1; assert(check(op)==EINVAL);
    op=copy; op.reserved=1; assert(check(op)==EINVAL);
    op=copy; op.op=0; assert(check(op)==EINVAL);
    op=copy; op.op=6; assert(check(op)==EINVAL);
    /* A blend reads four bytes for each pixel. */
    op=copy; op.op=WSCOMPOSE_BLEND; assert(check(op)==EFAULT);
    op.width=op.src_pitch=256; op.height=256; op.opacity=255;
    assert(check(op)==0 && out.opacity==255);
    op.src=one+2; assert(check(op)==EINVAL);
    op.src=one+524288-262144; assert(check(op)==0);
    op.src+=4; assert(check(op)==EFAULT);
    op.src=one; op.opacity=256; assert(check(op)==EINVAL);
    /* A RGB565 picture has two bytes for each pixel, and a mask has one. */
    op=copy; op.op=WSCOMPOSE_BLEND_RGB565; assert(check(op)==0);
    op.src=one+1; assert(check(op)==EINVAL);
    op=copy; op.op=WSCOMPOSE_MASK; op.color=0x1234;
    op.src=one+524288-230400; assert(check(op)==0 && out.color==0x1234);
    op.src++; assert(check(op)==EFAULT);
    op.src=one+1; assert(check(op)==0 && out.src==ONE_PA+1);
    /* A fill has no source. */
    op=copy; op.op=WSCOMPOSE_FILL; op.src=UINT64_MAX; op.src_pitch=0;
    op.color=0xffff;
    assert(check(op)==0 && out.color==0xffff);
    op.color=0x10000; assert(check(op)==EINVAL);
    puts("PASS wscompositor request bounds");
}
'''
a.work.mkdir(parents=True, exist_ok=True)
cfile = a.work / 'wscompositor-test.c'
exe = a.work / 'wscompositor-test'
cfile.write_text(prefix +
    cut(header, 'struct wsdisplayio_compose_op {', '};') +
    cut(header, '#define WSCOMPOSE_FILL', '#define WSCOMPOSE_MAX_OPS\t64') +
    cut(var, 'struct wscompositor_op {', '};') +
    cut(var, 'struct wscompositor_area {', '};') +
    cut(var, 'static inline unsigned int\nwscompositor_source_bytes(', '\n}') +
    cut(code, 'static int\nwscompositor_find(', '\n}') +
    cut(code, 'int\nwscompositor_translate(', '\n}') + suffix)
subprocess.run([str(cc), '-fuse-ld=lld', '-std=c11', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                str(cfile), '-o', str(exe)], env=env, check=True)
subprocess.run([str(exe)], env=env, check=True)
