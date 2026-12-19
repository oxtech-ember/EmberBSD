# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
# Origin: EmberBSD (AI-assisted).
"""Run GNU make with the free jobs of the enclosing bmake recipe."""

import os
import re
import signal
import stat
import subprocess
import sys


def run(argv):
    # bmake passes -J reader,writer to recursive recipes. Its '+' means one
    # free job. Leave interrupt and error tokens for bmake itself.
    flags = os.environ.pop('MAKEFLAGS', '')
    found = re.search(r'(?:^|\s)-J\s*(\d+),(\d+)(?=\s|$)', flags)
    if not found:
        return subprocess.call([argv[0], '-j1', *argv[1:]])
    reader, writer = map(int, found.groups())
    for fd in (reader, writer):
        if fd < 3 or not stat.S_ISFIFO(os.fstat(fd).st_mode) or os.get_blocking(fd):
            raise SystemExit('expected the nonblocking bmake job pipe')

    def stop(signum, frame):
        raise SystemExit(128 + signum)

    for sig in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, stop)
    slots = 0
    try:
        while True:
            try:
                token = os.read(reader, 1)
            except BlockingIOError:
                break
            if token != b'+':
                if token:
                    os.write(writer, token)
                raise SystemExit('bmake stopped the parallel build')
            slots += 1
        return subprocess.call([argv[0], f'-j{slots + 1}', *argv[1:]])
    finally:
        for _ in range(slots):
            os.write(writer, b'+')


if __name__ == '__main__':
    sys.exit(run(sys.argv[1:]))
