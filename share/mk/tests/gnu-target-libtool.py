#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Verify target libtool selection and changed-tool invalidation."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

p = argparse.ArgumentParser(description=__doc__)
for name in ('host-prefix', 'work-dir'):
    p.add_argument('--' + name, type=Path, required=True)
a = p.parse_args()
root = Path(__file__).resolve().parents[3]
host = a.host_prefix
with tempfile.TemporaryDirectory(dir=a.work_dir) as tmp:
    work = Path(tmp)
    source = work / 'source'
    source.mkdir()
    (source / 'configure').write_text('''"$MAKE" --version > configure-make
printf "%s" "$CC_PRINT_HEADERS_FILE" > configure-trace
mkdir -p host/sub nested header
cat > header/Makefile <<'HEADER'
all:
\tprintf unexpected > unexpected
header-only:
\tprintf generated > generated
HEADER
cat > host/sub/Makefile <<'HOSTSUB'
LIBTOOL=host-libtool
all:
\tprintf '%s\\n' '$(LIBTOOL)' > ../host-selected
\tprintf '%s\\n' '$(CFLAGS)' > ../host-flags
HOSTSUB
cat > nested/Makefile <<'NESTED'
LIBTOOL=wrong-libtool
all:
\tprintf '%s' "$$CC_PRINT_HEADERS_FILE" > make-trace
\tprintf '%s' '$(CC)' > make-cc
\tprintf '%s' "$$CCACHE_NODIRECT" > cache-mode
\t$(LIBTOOL) --tag=CC --mode=link
\tprintf '%s\\n' '$(CFLAGS)' > nested-flags
NESTED
cat > host/Makefile <<'HOST'
all:
\t$(MAKE) -C sub all
HOST
cat > Makefile <<'END'
all:
\t$(MAKE) -C nested all
\tprintf object > object

distclean:
\trm -f Makefile selected object marker
END
''')
    tool = work / 'selected libtool'
    tool.write_text('#!' + str(host / 'bin/mksh') + '\nprintf \"%s\\n\" \"$@\" > selected\n')
    tool.chmod(0o755)
    makefile = work / 'Makefile'
    makefile.write_text('''GNU_SOURCE= %s
GNU_OBJDIR= %s
GNU_BUILD_TRIPLE= host
GNU_HOST_TRIPLE= target
HOST_SH= %s
HOST_GMAKE= %s
GNU_TARGET_LIBTOOL= %s
CFLAGS= -DSELECTED=1
HOST_CFLAGS= -DHOST_ONLY=1
GNU_CONFIGURE_CFLAGS= -DPROBE=1
GNU_HOST_MAKE_DIRS= host
GNU_MAKE_DIRS= header .
GNU_MAKE_TARGETS.header= header-only
# A real build has bsd.host.mk from bsd.own.mk: it selects the host flags.
NEED_OWN_INSTALL_TARGET= no
USETOOLS= no
.include "%s"
.include "%s"
all: gnu-target-build
''' % (source, work / 'build', host / 'bin/mksh', host / 'bin/gmake',
       tool, root / 'share/mk/bsd.host.mk', root / 'share/mk/bsd.gnutarget.mk'))
    env = dict(os.environ, PATH=str(host / 'bin') + ':' + str(host / 'gnu/bin'),
               TMPDIR=str(a.work_dir), MAKEOVERRIDES='HOSTILE=1')
    cmd = [str(host / 'bin/bmake'), '-r', '-m', str(root / 'share/mk'), '-f', str(makefile), 'all']
    trace = str(work / 'headers.trace')
    cmd += ['GNU_HEADER_TRACE=' + trace, 'EMBER_CCACHE=/selected/ccache', 'CC=/selected/clang']
    result = subprocess.run(cmd, cwd=work, env=env, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(result.stdout + result.stderr)
    build = work / 'build'
    for marker in ('configure-trace', 'nested/make-trace'):
        if (build / marker).read_text() != trace:
            raise SystemExit('missing Clang header trace in ' + marker)
    if (build / 'nested/cache-mode').read_text() != '1':
        raise SystemExit('first build can skip compiler header measurements')
    if (build / 'nested/make-cc').read_text().strip() != '/selected/ccache /selected/clang':
        raise SystemExit('the recursive target did not select the compiler cache')
    if not (build / 'configure-make').read_text().startswith('GNU Make'):
        raise SystemExit('configure did not receive selected GNU make')
    if (build / 'header/generated').read_text() != 'generated' or (build / 'header/unexpected').exists():
        raise SystemExit('per-directory target selection failed')
    if (build / 'nested/selected').read_text().splitlines() != ['--tag=CC', '--mode=link']:
        raise SystemExit('selected libtool was not executed with its arguments')
    if (build / 'host/host-selected').read_text().strip() != 'host-libtool':
        raise SystemExit('separate host phase received target libtool')
    if (build / 'host/host-flags').read_text().strip() != '-DHOST_ONLY=1':
        raise SystemExit('recursive host phase lost its host-only flags')
    if (build / 'nested/nested-flags').read_text().strip() != '-DSELECTED=1':
        raise SystemExit('recursive target make lost actual build flags')
    (build / 'marker').write_text('old object context')
    result = subprocess.run(cmd, cwd=work, env=env, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(result.stdout + result.stderr)
    if (build / 'nested/make-trace').read_bytes() or (build / 'nested/cache-mode').read_bytes():
        raise SystemExit('the incremental build repeated header measurements')
    if (build / 'nested/make-cc').read_text().strip() != '/selected/ccache /selected/clang':
        raise SystemExit('the incremental build lost the compiler cache')
    if not (build / 'marker').exists():
        raise SystemExit('unchanged libtool discarded reusable objects')
    inputs = build / '.configure-inputs'
    lines = inputs.read_text().splitlines(keepends=True)
    inputs.write_text(''.join(line for line in lines if line.strip() not in
                              ('target-make-overrides=recursive', 'host-make-overrides=recursive')))
    result = subprocess.run(cmd, cwd=work, env=env, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(result.stdout + result.stderr)
    if (build / 'marker').exists():
        raise SystemExit('old make override semantics left stale objects')
    (build / 'marker').write_text('old tool context')
    tool.write_text(tool.read_text() + '# changed\n')
    result = subprocess.run(cmd, cwd=work, env=env, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(result.stdout + result.stderr)
    if (build / 'marker').exists():
        raise SystemExit('changed libtool left stale objects')
    if (build / '.configure-libtool').read_text() != tool.read_text():
        raise SystemExit('libtool identity was not updated')
    expected = tool.read_text()
    tool.unlink()
    failed = subprocess.run(cmd, cwd=work, env=env, capture_output=True, text=True)
    if failed.returncode == 0 or (build / '.configure-libtool').read_text() != expected:
        raise SystemExit('missing libtool did not fail without changing snapshot')

    # A producer without libtool ignores a libtool selected for the whole
    # build, even before that libtool exists (for example OpenSSH).
    plain = work / 'plain-source'
    plain.mkdir()
    (plain / 'configure').write_text('''cat > Makefile <<'END'
LIBTOOL=own-libtool
all:
\tprintf '%s\\n' '$(LIBTOOL)' > selected

distclean:
\trm -f Makefile selected
END
''')
    missing = work / 'not yet built libtool'
    for use, expect_ok in (('no', True), ('yes', False)):
        plain_build = work / ('plain-build-' + use)
        plain_makefile = work / ('Makefile.plain-' + use)
        plain_makefile.write_text('''GNU_SOURCE= %s
GNU_OBJDIR= %s
GNU_BUILD_TRIPLE= host
GNU_HOST_TRIPLE= target
HOST_SH= %s
HOST_GMAKE= %s
GNU_USE_TARGET_LIBTOOL= %s
.include "%s"
all: gnu-target-build
''' % (plain, plain_build, host / 'bin/mksh', host / 'bin/gmake', use,
           root / 'share/mk/bsd.gnutarget.mk'))
        plain_env = dict(env, GNU_TARGET_LIBTOOL=str(missing))
        result = subprocess.run([str(host / 'bin/bmake'), '-r', '-m', str(root / 'share/mk'), '-f', str(plain_makefile), 'all'],
                                cwd=work, env=plain_env, capture_output=True, text=True)
        if expect_ok != (result.returncode == 0):
            raise SystemExit('GNU_USE_TARGET_LIBTOOL=%s: unexpected status %d\n%s%s' %
                             (use, result.returncode, result.stdout, result.stderr))
    plain_build = work / 'plain-build-no'
    if (plain_build / 'selected').read_text().strip() != 'own-libtool':
        raise SystemExit('a producer without libtool received the selected libtool')
    if (plain_build / '.configure-libtool').exists():
        raise SystemExit('a producer without libtool recorded the selected libtool')
print('GNU target libtool selection and invalidation: PASS')
