#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
"""Test direct OpenSSL generator identity and cache reuse without Git."""
import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
tool = root / 'tools/prepare-generated.py'
spec = importlib.util.spec_from_file_location('openssl_generator', tool)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

with tempfile.TemporaryDirectory(prefix='openssl-generator-') as directory:
    work = Path(directory).resolve()
    tools = work / 'tools'
    tools.mkdir()
    module.TOOLS = tools
    for name in module.GENERATOR_FILES:
        (tools / name).write_text('original ' + name + '\n')

    expected = {name: hashlib.sha256((tools / name).read_bytes()).hexdigest()
                for name in module.GENERATOR_FILES}
    assert module.generator_identity() == expected
    before = module.generator_identity()
    changed_name = module.GENERATOR_FILES[1]
    (tools / changed_name).write_text('changed ' + changed_name + '\n')
    changed = module.generator_identity()
    assert changed and changed[changed_name] != before[changed_name]

    # Reject symlinks, missing files and unexpectedly large scripts.
    (tools / changed_name).unlink()
    outside = work / 'outside'
    outside.write_text('not a generator')
    (tools / changed_name).symlink_to(outside)
    assert module.generator_identity() is None
    (tools / changed_name).unlink()
    (tools / changed_name).write_text('x' * (module.MAX_GENERATOR_BYTES + 1))
    assert module.generator_identity() is None
    (tools / changed_name).write_text('restored ' + changed_name + '\n')

    source = work / 'source'
    source.mkdir()
    (source / 'Configure').write_text('stub')
    prepared = dict(format='emberbsd-prepared-source', version=1, package='security/openssl')
    (source / 'emberbsd-prepared-source.json').write_text(json.dumps(prepared))
    obj = work / 'obj'
    obj.mkdir()
    signature = dict(objects=str(obj), compiler={}, native_toolset={}, runtime={}, target={},
                     flags=[], common_sources={}, environment={'PATH': '/no/git'})
    (obj / '.prebuild-sdk-context.json').write_text(json.dumps(dict(
        format='emberbsd-sysroot-object-context', version=1, sources={}, signature=signature)))
    identity = module.input_identity(source, obj)
    (tools / changed_name).write_text('changed again ' + changed_name + '\n')
    changed_input = module.input_identity(source, obj)
    assert changed_input['generators'][changed_name] != identity['generators'][changed_name]
    (tools / changed_name).write_text('restored ' + changed_name + '\n')
    identity = module.input_identity(source, obj)

    # A cache hit must not spawn Git or another subprocess to identify scripts.
    original_run = module.subprocess.run
    def no_subprocess(*args, **kwargs):
        raise AssertionError('generator identity must not start a subprocess')
    module.subprocess.run = no_subprocess
    try:
        identity = module.input_identity(source, obj)
        assert identity and identity['generators'] == module.generator_identity()
        assert module.input_identity(source, obj) == identity
    finally:
        module.subprocess.run = original_run

    output = obj / 'generated'
    required = ('crypto.mk', 'crypto-shared.mk', 'default.mk', 'common.mk', 'ssl.mk',
                'ssl-shared.mk', 'apps.mk', 'legacy.mk', 'legacy-module.mk', 'test.mk', 'cli.mk',
                'libcrypto.ld', 'libssl.ld', 'crypto.expsym', 'ssl.expsym', 'providers/legacy.ld',
                'include/openssl/configuration.h', 'include/openssl/opensslv.h', 'configdata.pm',
                'crypto/buildinf.h')
    for name in required:
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('existing')
    digest = hashlib.sha256(json.dumps(identity, sort_keys=True, separators=(',', ':')).encode()).hexdigest()
    executable = sys.executable
    key = dict(source=str(source), inputs=digest, arch='x86_64', cpu='x86_64', python=executable,
               cc=executable, cc_args=[], family='clang', triplet='x86_64--netbsd', sysroot=str(work),
               perl=executable, gmake=executable, ar=executable, ranlib=executable,
               shell=executable, path='/no/git')
    output.mkdir(exist_ok=True)
    (output / '.owned').write_text(json.dumps(dict(format='emberbsd-openssl-generated', object_root=str(obj))))
    marker = output / '.complete'
    marker.write_text(json.dumps(dict(key=key)))
    before = marker.stat().st_mtime_ns
    sys.argv = ['prepare-generated.py', '--source', str(source), '--output', str(output),
                '--object-root', str(obj), '--arch', 'x86_64', '--cpu', 'x86_64',
                '--triplet', 'x86_64--netbsd', '--family', 'clang', '--cc', executable,
                '--sysroot', str(work), '--perl', executable, '--gmake', executable,
                '--ar', executable, '--ranlib', executable, '--shell', executable,
                '--path', '/no/git', '--tmpdir', str(work)]
    module.main()
    assert marker.stat().st_mtime_ns == before

print('PASS: direct generator bytes, unreliable inputs refused, no Git subprocess and actual no-op')
