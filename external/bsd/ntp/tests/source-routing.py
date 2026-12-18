#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
"""Check native NTP and libopts source bindings with selected bmake."""
import argparse
from pathlib import Path
import shlex
import subprocess

p = argparse.ArgumentParser(description=__doc__)
for name in ('make', 'source', 'libopts-source', 'tooldir'):
    p.add_argument('--' + name, required=True)
a = p.parse_args()
root = Path(__file__).resolve().parents[4]
producer = root / 'external/bsd/ntp/lib/libntp'
base = [a.make, '-m', str(root / 'share/mk'),
        'MAKECONF=/dev/null', '_SRC_TOP_=', 'NETBSDSRCDIR=' + str(root),
        'MACHINE=evbarm', 'MACHINE_ARCH=aarch64', 'USETOOLS=yes', 'TOOLDIR=' + a.tooldir]

def run(*args, directory=producer, stdin=None):
    return subprocess.run([*base, '-C', str(directory), *args], input=stdin,
                          capture_output=True, text=True)

for goal in ('obj', 'includes'):
    assert run('-n', goal).returncode == 0, goal
for goal in ('all', 'dependall', 'install'):
    result = run('-n', goal)
    assert result.returncode and 'Set EMBER_NTP_SOURCE' in result.stderr, goal
    result = run('EMBER_NTP_SOURCE=' + a.source, '-n', goal)
    assert result.returncode and 'Set EMBER_LIBOPTS_SOURCE' in result.stderr, goal
values = ['EMBER_NTP_SOURCE=' + a.source, 'EMBER_LIBOPTS_SOURCE=' + a.libopts_source]
selected = run(*values, '-V', '${IDIST}', '-V', '${NTP_LIBOPTS_SOURCE}')
assert selected.returncode == 0 and selected.stdout.splitlines() == [a.source, a.libopts_source]
assert run('EMBER_NTP_SOURCE=/missing/ntp', '-V', '${IDIST}').returncode
assert run('EMBER_NTP_SOURCE=' + a.source, 'EMBER_LIBOPTS_SOURCE=/missing/libopts', '-V', '${IDIST}').returncode
# bsd.sys.mk omits its .y.h rule with -n. Supply only that prerequisite.
plan = run(*values, '-f', 'Makefile', '-f', '-', '-n', 'ntp-keyword-gen',
           'HOST_CC=host-cc', 'EMBER_HOST_ABI_CPPFLAGS=-DHOST_CPP',
           'EMBER_HOST_ABI_CFLAGS=-DHOST_CC_FLAG',
           'EMBER_HOST_ABI_LDFLAGS=-Wl,HOST_LINK',
           directory=root / 'external/bsd/ntp/bin/ntpd', stdin='ntp_parser.h: .PHONY\n')
assert plan.returncode == 0, plan.stderr
command, = [shlex.split(line) for line in plan.stdout.splitlines()
            if line.startswith('host-cc ')]
for flag in ('-DHOST_CPP', '-DHOST_CC_FLAG', '-Wl,HOST_LINK'):
    assert flag in command, command
print('NTP source routing: PASS')
