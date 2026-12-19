#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Check selected gettext, libxml2, and tree-sitter producers with native bmake."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--netbsd-src')
for name in ('make', 'source', 'libxml2-source', 'tree-sitter-source', 'tooldir',
             'sysroot', 'shell', 'gmake', 'od', 'pkg-config', 'target-tools',
             'native-tools', 'msgfmt', 'xgettext', 'msgmerge', 'python', 'host-triplet'):
    p.add_argument('--' + name, required=True)
p.add_argument('--makeobjdirprefix')
a = p.parse_args()
root = Path(__file__).resolve().parents[4]
netbsd_src = a.netbsd_src or str(root)
with tempfile.TemporaryDirectory(prefix='gettext-source-routing-') as temporary:
    objprefix = a.makeobjdirprefix or str(Path(temporary) / 'obj')
    makeobjdir = Path(temporary) / 'explicit-object'
    makeobjdir.mkdir()
    base = [a.make, '-r', '-m', str(root / 'share/mk'), 'MAKECONF=/dev/null',
            '_SRC_TOP_=', 'NETBSDSRCDIR=' + netbsd_src, 'MACHINE=evbarm',
            'MACHINE_ARCH=aarch64', 'USETOOLS=yes', 'TOOLDIR=' + a.tooldir]
    options = ['MAKEOBJDIR=' + str(makeobjdir), 'MAKEOBJDIRPREFIX=' + objprefix]
    env = dict(os.environ, MAKESYSPATH=str(root / 'share/mk'))

    def run(directory, *args):
        return subprocess.run([*base, *options, '-C', str(root / directory), *args],
                              capture_output=True, text=True, env=env)

    flags = ['EMBER_GETTEXT_SOURCE=' + a.source,
             'EMBER_LIBXML2_SOURCE=' + a.libxml2_source,
             'EMBER_TREE_SITTER_SOURCE=' + a.tree_sitter_source,
             'HOST_SH=' + a.shell, 'HOST_GMAKE=' + a.gmake,
             'HOST_OD=' + a.od, 'HOST_PKG_CONFIG=' + a.pkg_config,
             'HOST_MSGFMT=' + a.msgfmt, 'HOST_XGETTEXT=' + a.xgettext,
             'HOST_MSGMERGE=' + a.msgmerge,
             'HOST_PYTHON=' + a.python,
             'EMBER_TARGET_TOOL_DIR=' + a.target_tools,
             'EMBER_NATIVE_TOOLS=' + a.native_tools,
             'EMBER_HOST_GNU_TRIPLE=' + a.host_triplet]

    for goal in ('obj', 'includes', 'clean', 'cleandir'):
        result = run('external/gpl2/gettext/gnu', *flags, '-n', goal)
        assert result.returncode == 0, (goal, result.stderr)
    mixed = run('external/gpl2/gettext/gnu', *flags, '-n', 'obj', 'all')
    assert mixed.returncode != 0 and 'common libxml2 producer must provide target pkg-config metadata' in mixed.stderr, \
        'mixed obj/all goals must not bypass GNU producer setup'
    query = run('external/gpl2/gettext/gnu', *flags,
                'DESTDIR=' + a.sysroot, '-V', '${GNU_SOURCE}',
                '-V', '${GNU_CONFIGURE_ENV}', '-V', '${GNU_CONFIGURE_DEPENDENCY}',
                '-V', '${GETTEXT_XML_OBJDIR}', '-V', '${GETTEXT_XML_SOURCE}',
                '-V', '${GETTEXT_TREE_SITTER_OBJDIR}', '-V', '${GETTEXT_TREE_SITTER_SOURCE}')
    assert query.returncode == 0, query.stderr
    lines = query.stdout.splitlines()
    assert len(lines) == 7, query.stdout
    assert lines[0] == a.source and lines[4] == a.libxml2_source
    assert lines[6] == a.tree_sitter_source
    assert 'PKG_CONFIG=' + a.pkg_config in lines[1]
    assert 'EMBER_GETTEXT_PLAIN_STYLE=yes' in lines[1]
    dependencies = lines[2].split()
    xml = Path(lines[3])
    tree_sitter = Path(lines[5])
    assert dependencies == [str(xml / 'gnu-build/.libs/libxml2.a'),
                            str(tree_sitter / 'libtree-sitter.a'),
                            str(tree_sitter / 'tree-sitter-uninstalled.pc')]
    assert str(tree_sitter) in lines[1]

    # The nbmake wrapper exports this expression, not a resolved directory.
    # A parent-side expansion would put both archives in the gettext tree.
    options.clear()
    env.pop('MAKEOBJDIRPREFIX', None)
    objects = Path(temporary).resolve() / 'objects'
    env['MAKEOBJDIR'] = '${.CURDIR:C,^' + str(root) + ',' + str(objects) + ',}'
    owners = ('external/gpl2/gettext/gnu', 'external/bsd/libxml2/gnu', 'external/mit/tree-sitter/lib')
    for owner in owners:
        (objects / owner).mkdir(parents=True)
    query = run(owners[0], *flags, '-v', '.OBJDIR', '-v', 'GETTEXT_XML_OBJDIR',
                '-v', 'GETTEXT_TREE_SITTER_OBJDIR')
    assert query.returncode == 0, query.stderr
    assert query.stdout.splitlines() == [str(objects / owner) for owner in owners], query.stdout
print('gettext, libxml2, and tree-sitter source routing: PASS')
